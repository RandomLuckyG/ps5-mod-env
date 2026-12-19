#include "injector.hpp"
#include "mem_engine.hpp"
#include "safety.hpp"
#include "log_hub.hpp"

#include <fcntl.h>
#include <elf.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <ps5/kernel.h>

namespace ps5mod {

Injector& Injector::instance() {
    static Injector inst;
    return inst;
}

void Injector::start() {
    if (running_.exchange(true)) return;
    pthread_create(&watchdog_tid_, nullptr, watchdog_thread_fn, this);
}

void Injector::stop() {
    if (!running_.exchange(false)) return;
    pthread_join(watchdog_tid_, nullptr);
}

void* Injector::watchdog_thread_fn(void* arg) {
    static_cast<Injector*>(arg)->watchdog_loop();
    return nullptr;
}

void Injector::watchdog_loop() {
    while (running_.load()) {
        uint64_t now = monotonic_ms();
        std::vector<PatchEntry> to_revert;
        {
            MutexGuard g(&mu_);
            for (auto& p : patches_) {
                if (p.active && p.is_probe && p.probe_revert_at_ms > 0 && now >= p.probe_revert_at_ms) {
                    to_revert.push_back(p);
                    p.active = false;
                    p.probe_revert_at_ms = 0;
                }
            }
            for (auto& m : modules_) {
                if (!m.healthy_500ms && now - m.injected_at_ms >= 500) {
                    m.healthy_500ms = MemEngine::instance().is_process_alive(m.pid);
                }
                if (!m.healthy_3000ms && now - m.injected_at_ms >= 3000) {
                    m.healthy_3000ms = MemEngine::instance().is_process_alive(m.pid);
                    LogHub::instance().push("daemon", m.healthy_3000ms ? "INFO" : "ERROR",
                        "SPRX +3000ms heartbeat for " + m.path + ": " + (m.healthy_3000ms ? "HEALTHY" : "CRASHED"));
                }
            }
        }
        for (const auto& p : to_revert) {
            std::string err;
            MemEngine::instance().write_mem_raw(p.pid, p.addr, p.orig_bytes.data(), p.orig_bytes.size(), err);
            LogHub::instance().push("daemon", "INFO", "Probe auto-reverted patch #" + std::to_string(p.id) + " (" + p.name + ")");
        }
        usleep(50000);
    }
}

bool Injector::check_loader_ready(pid_t pid, std::string& err_hint) const {
    if (!MemEngine::instance().is_process_alive(pid)) {
        err_hint = "Target process is not alive";
        return false;
    }
    uint32_t lk_handle = 0;
    if (kernel_dynlib_handle(pid, "libkernel.sprx", &lk_handle) != 0 &&
        kernel_dynlib_handle(pid, "libkernel_sys.sprx", &lk_handle) != 0) {
        err_hint = "Target process has not finished loading libkernel";
        return false;
    }
    if (MemEngine::instance().get_image_base(pid) == 0) {
        err_hint = "Target eboot.bin ImageBase not yet mapped";
        return false;
    }
    return true;
}

static bool read_file_bytes(const std::string& path, std::vector<uint8_t>& out) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 32 * 1024 * 1024) {
        close(fd);
        return false;
    }
    out.resize(static_cast<size_t>(st.st_size));
    size_t total = 0;
    while (total < out.size()) {
        ssize_t n = read(fd, out.data() + total, out.size() - total);
        if (n <= 0) break;
        total += static_cast<size_t>(n);
    }
    close(fd);
    return total == out.size();
}

// Manual ELF64 mapping fallback with PT_LOAD copy + R_X86_64_RELATIVE / JMP_SLOT resolution
bool Injector::manual_map_elf(pid_t pid, const std::vector<uint8_t>& elf_bytes,
                              uint64_t& base_out, std::string& err_code, std::string& err_hint) {
    size_t elf_off = 0;
    // Unwrap FSELF header if present (magic 0x1D3D154F -> locate embedded \x7fELF)
    if (elf_bytes.size() >= 4 &&
        elf_bytes[0] == 0x4F && elf_bytes[1] == 0x15 && elf_bytes[2] == 0x3D && elf_bytes[3] == 0x1D) {
        bool found = false;
        for (size_t i = 0x20; i + sizeof(Elf64_Ehdr) < elf_bytes.size(); i += 4) {
            if (elf_bytes[i] == 0x7F && elf_bytes[i + 1] == 'E' &&
                elf_bytes[i + 2] == 'L' && elf_bytes[i + 3] == 'F') {
                elf_off = i;
                found = true;
                break;
            }
        }
        if (!found) {
            err_code = "E_FSELF_PARSE";
            err_hint = "FSELF container does not contain an uncompressed ELF64 image";
            return false;
        }
    }

    if (elf_off + sizeof(Elf64_Ehdr) > elf_bytes.size()) {
        err_code = "E_ELF_INVALID";
        err_hint = "File too small for ELF64 header";
        return false;
    }

    const uint8_t* base_ptr = elf_bytes.data() + elf_off;
    size_t elf_len = elf_bytes.size() - elf_off;
    auto* eh = reinterpret_cast<const Elf64_Ehdr*>(base_ptr);
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS64) {
        err_code = "E_ELF_INVALID";
        err_hint = "Not a valid ELF64 binary";
        return false;
    }

    uint64_t max_vaddr = 0;
    const Elf64_Phdr* phdrs = reinterpret_cast<const Elf64_Phdr*>(base_ptr + eh->e_phoff);
    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        if (phdrs[i].p_type == PT_LOAD) {
            uint64_t end = phdrs[i].p_vaddr + phdrs[i].p_memsz;
            if (end > max_vaddr) max_vaddr = end;
        }
    }
    if (max_vaddr == 0 || max_vaddr > 16ULL * 1024 * 1024) {
        err_code = "E_ELF_SIZE";
        err_hint = "Invalid PT_LOAD span for manual mapping";
        return false;
    }

    // Allocate private executable region via remote mmap
    uint64_t remote_base = 0;
    size_t map_len = (static_cast<size_t>(max_vaddr) + 0x3FFF) & ~0x3FFFULL;
    if (!MemEngine::instance().alloc_private_trampoline(pid, map_len, remote_base, err_code, err_hint)) {
        return false;
    }

    std::vector<uint8_t> image(map_len, 0);
    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        if (phdrs[i].p_type == PT_LOAD && phdrs[i].p_offset + phdrs[i].p_filesz <= elf_len) {
            memcpy(image.data() + phdrs[i].p_vaddr, base_ptr + phdrs[i].p_offset, phdrs[i].p_filesz);
        }
    }

    // Process PT_DYNAMIC relocations (R_X86_64_RELATIVE & JMP_SLOT via libkernel dlsym)
    uint64_t rela_off = 0, rela_sz = 0, jmprel_off = 0, jmprel_sz = 0;
    uint64_t symtab_off = 0, strtab_off = 0;
    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        if (phdrs[i].p_type == PT_DYNAMIC && phdrs[i].p_offset + phdrs[i].p_filesz <= elf_len) {
            auto* dyn = reinterpret_cast<const Elf64_Dyn*>(base_ptr + phdrs[i].p_offset);
            size_t count = phdrs[i].p_filesz / sizeof(Elf64_Dyn);
            for (size_t d = 0; d < count && dyn[d].d_tag != DT_NULL; ++d) {
                switch (dyn[d].d_tag) {
                    case DT_RELA:     rela_off = dyn[d].d_un.d_ptr; break;
                    case DT_RELASZ:   rela_sz = dyn[d].d_un.d_val; break;
                    case DT_JMPREL:   jmprel_off = dyn[d].d_un.d_ptr; break;
                    case DT_PLTRELSZ: jmprel_sz = dyn[d].d_un.d_val; break;
                    case DT_SYMTAB:   symtab_off = dyn[d].d_un.d_ptr; break;
                    case DT_STRTAB:   strtab_off = dyn[d].d_un.d_ptr; break;
                }
            }
        }
    }

    uint32_t lk_handle = 0;
    kernel_dynlib_handle(pid, "libkernel.sprx", &lk_handle);

    std::string unresolved;
    auto apply_rela_table = [&](uint64_t tbl_vaddr, uint64_t tbl_sz) {
        if (!tbl_vaddr || !tbl_sz || tbl_vaddr + tbl_sz > image.size()) return;
        auto* rels = reinterpret_cast<const Elf64_Rela*>(image.data() + tbl_vaddr);
        size_t n = tbl_sz / sizeof(Elf64_Rela);
        for (size_t i = 0; i < n; ++i) {
            uint32_t rtype = ELF64_R_TYPE(rels[i].r_info);
            uint32_t rsym  = ELF64_R_SYM(rels[i].r_info);
            if (rels[i].r_offset + 8 > image.size()) continue;
            if (rtype == R_X86_64_RELATIVE) {
                uint64_t val = remote_base + static_cast<uint64_t>(rels[i].r_addend);
                memcpy(image.data() + rels[i].r_offset, &val, 8);
            } else if ((rtype == 7 /* R_X86_64_JMP_SLOT */ || rtype == 6 /* R_X86_64_GLOB_DAT */ ||
                        rtype == 1 /* R_X86_64_64 */) && symtab_off && strtab_off) {
                auto* syms = reinterpret_cast<const Elf64_Sym*>(image.data() + symtab_off);
                const char* name = reinterpret_cast<const char*>(image.data() + strtab_off + syms[rsym].st_name);
                intptr_t resolved = 0;
                if (syms[rsym].st_shndx != 0) {  // defined inside the plugin itself
                    resolved = static_cast<intptr_t>(remote_base + syms[rsym].st_value);
                } else {
                    resolved = kernel_dynlib_dlsym(pid, lk_handle, name);
                    if (resolved <= 0) resolved = kernel_dynlib_resolve(pid, lk_handle, name);
                }
                if (resolved > 0) {
                    uint64_t val = static_cast<uint64_t>(resolved) + static_cast<uint64_t>(rels[i].r_addend);
                    memcpy(image.data() + rels[i].r_offset, &val, 8);
                } else {
                    unresolved += unresolved.empty() ? name : std::string(", ") + name;
                }
            }
        }
    };

    apply_rela_table(rela_off, rela_sz);
    apply_rela_table(jmprel_off, jmprel_sz);
    if (!unresolved.empty()) {  // a null import would crash the game on first use
        err_code = "E_UNRESOLVED_IMPORT";
        err_hint = "Imports not found in libkernel: " + unresolved;
        return false;
    }

    std::string werr;
    if (!MemEngine::instance().write_mem_raw(pid, remote_base, image.data(), image.size(), werr)) {
        err_code = "E_MEM_WRITE";
        err_hint = werr;
        return false;
    }

    // Entry point: e_entry, or an exported module_start (shared objects have e_entry == 0)
    uint64_t entry = eh->e_entry;
    bool has_entry = entry != 0;  // module_start itself may sit at offset 0
    if (!has_entry && eh->e_shoff && eh->e_shentsize == sizeof(Elf64_Shdr) &&
        eh->e_shoff + static_cast<uint64_t>(eh->e_shnum) * sizeof(Elf64_Shdr) <= elf_len) {
        auto* sh = reinterpret_cast<const Elf64_Shdr*>(base_ptr + eh->e_shoff);
        for (uint16_t i = 0; i < eh->e_shnum && !has_entry; ++i) {
            if (sh[i].sh_type != SHT_DYNSYM || sh[i].sh_link >= eh->e_shnum) continue;
            const Elf64_Shdr& str = sh[sh[i].sh_link];
            if (sh[i].sh_offset + sh[i].sh_size > elf_len || str.sh_offset + str.sh_size > elf_len) continue;
            auto* sym = reinterpret_cast<const Elf64_Sym*>(base_ptr + sh[i].sh_offset);
            for (size_t k = 0; k < sh[i].sh_size / sizeof(Elf64_Sym); ++k) {
                if (sym[k].st_shndx == 0 || sym[k].st_name + sizeof("module_start") > str.sh_size) continue;
                if (memcmp(base_ptr + str.sh_offset + sym[k].st_name, "module_start", sizeof("module_start")) == 0) {
                    entry = sym[k].st_value;
                    has_entry = true;
                    break;
                }
            }
        }
    }
    if (!has_entry || entry >= map_len) {
        err_code = "E_NO_ENTRY";
        err_hint = "Plugin has neither an entry point nor an exported module_start";
        return false;
    }
    uint64_t args[6] = {0, 0, 0, 0, 0, 0};
    uint64_t ret = 0;
    if (!MemEngine::instance().remote_call(pid, remote_base + entry, args, ret, err_code, err_hint)) {
        return false;
    }
    if (static_cast<int32_t>(ret) < 0) {
        err_code = "E_MODULE_START";
        err_hint = "module_start returned " + std::to_string(static_cast<int32_t>(ret));
        return false;
    }

    base_out = remote_base;
    return true;
}

bool Injector::inject_sprx(pid_t pid, const std::string& sprx_path, bool force_manual_map,
                           InjectedModule& out, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!MemEngine::instance().get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }
    if (!check_loader_ready(pid, err_hint)) {
        err_code = "E_LOADER_NOT_READY";
        return false;
    }

    std::string canon, perr;
    if (!SafetyGuard::instance().is_read_path_allowed(sprx_path, canon, perr)) {
        err_code = "E_PATH_FORBIDDEN";
        err_hint = perr;
        return false;
    }
    struct stat st{};
    if (stat(canon.c_str(), &st) != 0) {
        err_code = "E_FILE_NOT_FOUND";
        err_hint = "SPRX file not found: " + canon;
        return false;
    }

    std::string bpath;
    SafetyGuard::instance().ensure_first_write_backup(pi.title_id, bpath);

    int32_t handle = 0;
    uint64_t base_addr = 0;
    std::string method = "sceKernelLoadStartModule";

    bool loaded = false;
    if (!force_manual_map) {
        uint32_t lk_handle = 0;
        if (kernel_dynlib_handle(pid, "libkernel.sprx", &lk_handle) == 0 ||
            kernel_dynlib_handle(pid, "libkernel_sys.sprx", &lk_handle) == 0) {
            intptr_t load_fn = kernel_dynlib_dlsym(pid, lk_handle, "sceKernelLoadStartModule");
            uint64_t str_page = 0;
            std::string tmp_code, tmp_hint;
            if (load_fn > 0 && MemEngine::instance().alloc_private_trampoline(pid, 16384, str_page, tmp_code, tmp_hint)) {
                std::string werr;
                MemEngine::instance().write_mem_raw(pid, str_page, canon.c_str(), canon.size() + 1, werr);
                uint64_t args[6] = {str_page, 0, 0, 0, 0, 0};
                uint64_t ret = 0;
                if (MemEngine::instance().remote_call(pid, static_cast<uint64_t>(load_fn), args, ret, tmp_code, tmp_hint)) {
                    int32_t h = static_cast<int32_t>(ret);
                    if (h > 0) {
                        handle = h;
                        base_addr = static_cast<uint64_t>(kernel_dynlib_mapbase_addr(pid, static_cast<uint32_t>(h)));
                        loaded = true;
                    }
                }
            }
        }
    }

    if (!loaded) {
        method = "manual_map";
        std::vector<uint8_t> elf_bytes;
        if (!read_file_bytes(canon, elf_bytes)) {
            err_code = "E_READ_FAILED";
            err_hint = "Failed to read SPRX/ELF file for manual mapping";
            return false;
        }
        if (!manual_map_elf(pid, elf_bytes, base_addr, err_code, err_hint)) {
            return false;
        }
        loaded = true;
    }

    // +500ms immediate health check
    usleep(500000);
    bool h500 = MemEngine::instance().is_process_alive(pid);

    InjectedModule mod;
    {
        MutexGuard g(&mu_);
        mod.id = next_mod_id_++;
        mod.pid = pid;
        mod.title_id = pi.title_id;
        mod.path = canon;
        mod.method = method;
        mod.handle = handle;
        mod.base_addr = base_addr;
        mod.injected_at_ms = monotonic_ms();
        mod.healthy_500ms = h500;
        mod.healthy_3000ms = false;
        modules_.push_back(mod);
    }
    out = mod;
    LogHub::instance().push("daemon", "INFO", "Injected " + canon + " via " + method + " into " + pi.title_id);
    notify_toast("ps5_mod_env: Loaded " + canon.substr(canon.find_last_of('/') + 1));
    return true;
}

std::vector<InjectedModule> Injector::list_injected() const {
    MutexGuard g(&mu_);
    return modules_;
}

static bool parse_aob_string(const std::string& aob, std::vector<uint8_t>& pat, std::vector<uint8_t>& mask) {
    pat.clear();
    mask.clear();
    size_t i = 0;
    while (i < aob.size()) {
        while (i < aob.size() && isspace(static_cast<unsigned char>(aob[i]))) ++i;
        if (i >= aob.size()) break;
        size_t j = i;
        while (j < aob.size() && !isspace(static_cast<unsigned char>(aob[j]))) ++j;
        std::string tok = aob.substr(i, j - i);
        if (tok == "?" || tok == "??" || tok == "*") {
            pat.push_back(0);
            mask.push_back(0);
        } else if (tok.size() == 2) {
            int hi = hex_nibble(tok[0]);
            int lo = hex_nibble(tok[1]);
            if (hi < 0 || lo < 0) return false;
            pat.push_back(static_cast<uint8_t>((hi << 4) | lo));
            mask.push_back(1);
        } else {
            return false;
        }
        i = j;
    }
    return !pat.empty();
}

bool Injector::apply_patch(pid_t pid, const std::string& name, uint64_t addr, bool is_rva,
                           const std::vector<uint8_t>& orig_expected,
                           const std::vector<uint8_t>& new_bytes,
                           const std::string& aob_fallback,
                           uint32_t probe_ms,
                           PatchEntry& out, std::string& err_code, std::string& err_hint) {
    if (new_bytes.empty()) {
        err_code = "E_INVALID_ARG";
        err_hint = "Patch new_bytes is empty";
        return false;
    }
    ProcInfo pi;
    if (!MemEngine::instance().get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }

    uint64_t base = MemEngine::instance().get_image_base(pid);
    uint64_t target_va = is_rva ? (base + addr) : addr;

    // Original-bytes guard + AOB fallback
    std::vector<uint8_t> cur(new_bytes.size());
    std::string rerr;
    bool addr_valid = MemEngine::instance().read_mem(pid, target_va, cur.data(), cur.size(), rerr);

    if (!orig_expected.empty()) {
        bool matches = addr_valid && cur.size() >= orig_expected.size() &&
                       memcmp(cur.data(), orig_expected.data(), orig_expected.size()) == 0;
        if (!matches) {
            if (!aob_fallback.empty()) {
                std::vector<uint8_t> pat, mask;
                std::vector<ScanResult> found;
                std::string serr;
                if (parse_aob_string(aob_fallback, pat, mask) &&
                    MemEngine::instance().scan_exact(pid, pat, mask, 2, true, found, serr) &&
                    found.size() == 1) {
                    target_va = found[0].addr;
                    MemEngine::instance().read_mem(pid, target_va, cur.data(), cur.size(), rerr);
                    matches = true;
                }
            }
            if (!matches) {
                err_code = "E_ORIG_BYTES_MISMATCH";
                err_hint = "Original bytes at " + hex_u64(target_va) + " did not match expected guard (got " +
                           hex_encode(cur.data(), cur.size()) + ")";
                return false;
            }
        }
    }

    if (!MemEngine::instance().write_mem(pid, target_va, new_bytes.data(), new_bytes.size(), err_code, err_hint)) {
        return false;
    }

    PatchEntry pe;
    {
        MutexGuard g(&mu_);
        pe.id = next_patch_id_++;
        pe.pid = pid;
        pe.title_id = pi.title_id;
        pe.name = name.empty() ? ("patch_" + std::to_string(pe.id)) : name;
        pe.addr = target_va;
        pe.rva = (base && target_va >= base) ? (target_va - base) : 0;
        pe.orig_bytes = cur;
        pe.new_bytes = new_bytes;
        pe.active = true;
        pe.is_probe = (probe_ms > 0);
        pe.probe_revert_at_ms = probe_ms ? (monotonic_ms() + probe_ms) : 0;
        patches_.push_back(pe);
    }
    out = pe;
    LogHub::instance().push("daemon", "INFO", "Applied " + std::string(pe.is_probe ? "PROBE " : "") +
                            "patch #" + std::to_string(pe.id) + " (" + pe.name + ") at " + hex_u64(target_va));
    return true;
}

bool Injector::rollback_patch(uint64_t id, std::string& err_code, std::string& err_hint) {
    PatchEntry target;
    bool found = false;
    {
        MutexGuard g(&mu_);
        for (auto& p : patches_) {
            if (p.id == id && p.active) {
                target = p;
                p.active = false;
                p.probe_revert_at_ms = 0;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        err_code = "E_PATCH_NOT_FOUND";
        err_hint = "Active patch #" + std::to_string(id) + " not found";
        return false;
    }
    std::string werr;
    if (!MemEngine::instance().write_mem_raw(target.pid, target.addr,
                                             target.orig_bytes.data(), target.orig_bytes.size(), werr)) {
        err_code = "E_MEM_WRITE";
        err_hint = werr;
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Rolled back patch #" + std::to_string(id));
    return true;
}

size_t Injector::rollback_all(pid_t pid) {
    std::vector<PatchEntry> to_rb;
    {
        MutexGuard g(&mu_);
        for (auto& p : patches_) {
            if (p.active && (pid < 0 || p.pid == pid)) {
                to_rb.push_back(p);
                p.active = false;
                p.probe_revert_at_ms = 0;
            }
        }
    }
    size_t count = 0;
    for (auto it = to_rb.rbegin(); it != to_rb.rend(); ++it) {
        std::string werr;
        if (MemEngine::instance().write_mem_raw(it->pid, it->addr,
                                                it->orig_bytes.data(), it->orig_bytes.size(), werr)) {
            ++count;
        }
    }
    return count;
}

void Injector::clear_patch_cache() {
    MutexGuard g(&mu_);
    patches_.clear();
}

std::vector<PatchEntry> Injector::list_patches() const {
    MutexGuard g(&mu_);
    return patches_;
}

// Lightweight parser for /data/user/patches/xml_prospero/<TitleID>.xml
bool Injector::load_xml_prospero(pid_t pid, const std::string& title_id, size_t& applied_count,
                                 std::string& err_code, std::string& err_hint) {
    applied_count = 0;
    if (title_id.empty() || title_id.find('/') != std::string::npos || title_id.find("..") != std::string::npos) {
        err_code = "E_INVALID_ARG";
        err_hint = "Invalid Title ID";
        return false;
    }
    std::string path = "/data/user/patches/xml_prospero/" + title_id + ".xml";
    std::vector<uint8_t> raw;
    if (!read_file_bytes(path, raw)) {
        err_code = "E_FILE_NOT_FOUND";
        err_hint = "XML patch file not found: " + path;
        return false;
    }
    std::string xml(reinterpret_cast<const char*>(raw.data()), raw.size());
    size_t pos = 0;
    while ((pos = xml.find("<PatchLine", pos)) != std::string::npos) {
        size_t end = xml.find("/>", pos);
        if (end == std::string::npos) break;
        std::string tag = xml.substr(pos, end - pos);
        pos = end + 2;

        auto get_attr = [&](const std::string& k) -> std::string {
            std::string needle = k + "=\"";
            size_t a = tag.find(needle);
            if (a == std::string::npos) return "";
            a += needle.size();
            size_t b = tag.find('"', a);
            return (b == std::string::npos) ? "" : tag.substr(a, b - a);
        };

        std::string addr_s = get_attr("Address");
        std::string val_s  = get_attr("Value");
        std::string orig_s = get_attr("Original");
        if (addr_s.empty() || val_s.empty()) continue;

        uint64_t rva = strtoull(addr_s.c_str(), nullptr, 16);
        std::vector<uint8_t> new_b, orig_b;
        if (!hex_decode(val_s, new_b)) continue;
        if (!orig_s.empty()) hex_decode(orig_s, orig_b);

        PatchEntry pe;
        std::string ec, eh;
        if (apply_patch(pid, "xml_prospero_" + addr_s, rva, true, orig_b, new_b, "", 0, pe, ec, eh)) {
            ++applied_count;
        }
    }
    return true;
}

} // namespace ps5mod
