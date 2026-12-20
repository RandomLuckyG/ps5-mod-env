#include "injector.hpp"
#include <errno.h>
#include <algorithm>
#include <map>
#include <set>
#include <dirent.h>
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

// ---------------------------------------------------------------------------------------------
// XML patch engine (PS Patch System / GoldHEN / VI-Patch format)
//   <Patch><TitleID><ID>PPSA38500</ID></TitleID>
//     <Metadata Title=".." Name="60 FPS" Note=".." Author=".." PatchVer="1.0" AppVer="01.002.001"
//               AppElf="eboot.bin" [ImageBase="0x400000"] [isEnabled="true"]>
//       <PatchList><Line Type="bytes" Address="0x045ec831" Value="9090909090909090"/></PatchList>
//     </Metadata></Patch>
// Address is a link-time virtual address relative to ImageBase (default 0x400000) and is rebased onto
// the live image. The file has no enable flag: the selection is chosen by name through the API and
// kept in /data/ps5_mod_env/xml_enabled.txt (isEnabled="true" in the file is honored as well).
// The older <PatchLine> form written by this project's exporter keeps its RVA addresses.
// ---------------------------------------------------------------------------------------------
static std::string xml_attr(const std::string& tag, const char* key) {
    std::string needle = std::string(key) + "=\"";
    size_t p = 0;
    while ((p = tag.find(needle, p)) != std::string::npos) {
        if (p == 0 || isspace(static_cast<unsigned char>(tag[p - 1]))) {
            size_t a = p + needle.size();
            size_t e = tag.find('"', a);
            return e == std::string::npos ? "" : tag.substr(a, e - a);
        }
        p += needle.size();
    }
    return "";
}

static std::string lower_str(std::string s) {
    for (char& ch : s) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    return s;
}

static std::string xml_unescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (s.compare(i, 5, "&amp;") == 0) { o += '&'; i += 4; continue; }
            if (s.compare(i, 4, "&lt;") == 0) { o += '<'; i += 3; continue; }
            if (s.compare(i, 4, "&gt;") == 0) { o += '>'; i += 3; continue; }
            if (s.compare(i, 6, "&quot;") == 0) { o += '"'; i += 5; continue; }
            if (s.compare(i, 6, "&apos;") == 0) { o += '\''; i += 5; continue; }
        }
        o += s[i];
    }
    return o;
}

// "01.000.021" vs "01.00": numeric segments with trailing zero segments ignored
static bool app_ver_equal(const std::string& a, const std::string& b) {
    auto segs = [](const std::string& s) {
        std::vector<long> v;
        size_t i = 0;
        while (i <= s.size()) {
            size_t j = s.find('.', i);
            if (j == std::string::npos) j = s.size();
            v.push_back(strtol(s.substr(i, j - i).c_str(), nullptr, 10));
            i = j + 1;
        }
        while (!v.empty() && v.back() == 0) v.pop_back();
        return v;
    };
    return segs(a) == segs(b);
}

// AppVer may list several versions ("01.00,01.01"); "mask" means any version
static bool app_ver_list_matches(const std::string& list, const std::string& have) {
    if (list.empty() || have.empty()) return true;
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() && (list[i] == ',' || list[i] == ';' || list[i] == '|' || isspace(static_cast<unsigned char>(list[i])))) ++i;
        size_t j = i;
        while (j < list.size() && !(list[j] == ',' || list[j] == ';' || list[j] == '|' || isspace(static_cast<unsigned char>(list[j])))) ++j;
        if (j > i) {
            std::string v = list.substr(i, j - i);
            if (lower_str(v) == "mask" || app_ver_equal(v, have)) return true;
        }
        i = j;
    }
    return false;
}

static bool xml_number(const std::string& in, bool is_signed_ok, uint64_t& out) {
    std::string v;
    for (char ch : in) if (!isspace(static_cast<unsigned char>(ch))) v.push_back(ch);
    if (v.empty()) return false;
    int base = 10;
    if (v[0] == '$' || v[0] == '#') { v = v.substr(1); base = 16; }
    else if (v.size() > 1 && v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) base = 16;
    if (v.empty()) return false;
    char* end = nullptr;
    errno = 0;
    if (is_signed_ok && base == 10 && v[0] == '-') out = static_cast<uint64_t>(strtoll(v.c_str(), &end, 10));
    else out = strtoull(v.c_str(), &end, base);
    return end && *end == '\0' && errno == 0;
}

static std::string xml_unescape_text(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { o += s[i]; continue; }
        char n = s[++i];
        if (n == 'n') o += '\n';
        else if (n == 't') o += '\t';
        else if (n == 'r') o += '\r';
        else if (n == '0') o += '\0';
        else if (n == '\\') o += '\\';
        else if (n == 'x' && i + 2 < s.size() + 0 && isxdigit(static_cast<unsigned char>(s[i + 1])) && isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            o += static_cast<char>(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else o += n;
    }
    return o;
}

static bool xml_hex_bytes(const std::string& val, std::vector<uint8_t>& out) {
    std::string h;
    for (char ch : val) if (!isspace(static_cast<unsigned char>(ch)) && ch != ',') h.push_back(ch);
    if (h.size() > 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h = h.substr(2);
    return hex_decode(h, out) && !out.empty();
}

// Value of a <Line> as bytes (little endian). "mask" / "mask_jump32" are handled by the caller.
static bool xml_line_bytes(const std::string& type, const std::string& val, std::vector<uint8_t>& out) {
    out.clear();
    std::string t = lower_str(type);
    auto num = [&](size_t nbytes) {
        uint64_t v = 0;
        if (!xml_number(val, true, v)) return false;
        for (size_t i = 0; i < nbytes; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
        return true;
    };
    if (t == "byte") return num(1);
    if (t == "bytes16") return num(2);
    if (t == "bytes32") return num(4);
    if (t == "bytes64") return num(8);
    if (t == "bytes") return xml_hex_bytes(val, out);
    if (t == "float32") { float f = strtof(val.c_str(), nullptr); out.resize(4); memcpy(out.data(), &f, 4); return true; }
    if (t == "float64") { double d = strtod(val.c_str(), nullptr); out.resize(8); memcpy(out.data(), &d, 8); return true; }
    if (t == "utf8") { std::string u = xml_unescape_text(val); out.assign(u.begin(), u.end()); return !out.empty(); }
    if (t == "utf16") {
        std::string u = xml_unescape_text(val);
        for (unsigned char ch : u) { out.push_back(ch); out.push_back(0); }
        return !out.empty();
    }
    return false;
}

struct XmlBlock {
    std::string file, name, title, note, author, patch_ver, app_ver, app_elf, enabled_attr, body;
    uint64_t image_base = 0x400000;
    size_t lines = 0;
};

static bool xml_is_ps_title(const std::string& tid) {
    return tid.size() >= 4 && (tid.compare(0, 4, "PPSA") == 0 || tid.compare(0, 4, "CUSA") == 0 ||
                               tid.compare(0, 4, "PPSB") == 0 || tid.compare(0, 4, "CUSB") == 0);
}

static void xml_collect_files(const std::string& dir, const std::string& title_id, int depth,
                              std::vector<std::string>& files) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string n = ent->d_name;
        if (n == "." || n == "..") continue;
        std::string full = dir + "/" + n;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 1) xml_collect_files(full, title_id, depth + 1, files);
        } else if (n.size() > 4 && n.compare(0, title_id.size(), title_id) == 0 &&
                   lower_str(n.substr(n.size() - 4)) == ".xml") {
            files.push_back(full);
        }
    }
    closedir(d);
}

static std::vector<XmlBlock> xml_load_blocks(const std::string& title_id) {
    static const char* kDirs[] = {"/data/user/patches/xml_prospero", "/data/user/patches/xml_orbis",
                                  "/data/user/patches", "/data/patches/xml", "/data/GoldHEN/patches/xml"};
    std::vector<std::string> files;
    for (const char* dir : kDirs) xml_collect_files(dir, title_id, (std::string(dir) == "/data/user/patches") ? 1 : 0, files);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());

    std::vector<XmlBlock> out;
    for (const auto& path : files) {
        std::vector<uint8_t> raw;
        if (!read_file_bytes(path, raw)) continue;
        std::string xml(reinterpret_cast<const char*>(raw.data()), raw.size());
        size_t mp = 0;
        bool any = false;
        while ((mp = xml.find("<Metadata", mp)) != std::string::npos) {
            size_t te = xml.find('>', mp);
            size_t me = xml.find("</Metadata>", te == std::string::npos ? mp : te);
            if (te == std::string::npos || me == std::string::npos) break;
            std::string tag = xml.substr(mp, te - mp);
            XmlBlock b;
            b.file = path;
            b.name = xml_unescape(xml_attr(tag, "Name"));
            b.title = xml_unescape(xml_attr(tag, "Title"));
            b.note = xml_unescape(xml_attr(tag, "Note"));
            b.author = xml_unescape(xml_attr(tag, "Author"));
            b.patch_ver = xml_attr(tag, "PatchVer");
            b.app_ver = xml_attr(tag, "AppVer");
            b.app_elf = xml_attr(tag, "AppElf");
            b.enabled_attr = lower_str(xml_attr(tag, "isEnabled"));
            std::string ib = xml_attr(tag, "ImageBase");
            uint64_t ibv = 0;
            if (!ib.empty() && xml_number(ib, false, ibv) && ibv) b.image_base = ibv;
            b.body = xml.substr(te + 1, me - te - 1);
            for (size_t p = 0; (p = b.body.find("<Line", p)) != std::string::npos; ++p) ++b.lines;
            for (size_t p = 0; (p = b.body.find("<PatchLine", p)) != std::string::npos; ++p) ++b.lines;
            out.push_back(std::move(b));
            any = true;
            mp = me + 11;
        }
        if (!any && xml.find("<PatchLine") != std::string::npos) {   // bare legacy file
            XmlBlock b;
            b.file = path;
            b.name = path.substr(path.rfind('/') + 1);
            b.body = xml;
            b.enabled_attr = "true";
            for (size_t p = 0; (p = b.body.find("<PatchLine", p)) != std::string::npos; ++p) ++b.lines;
            out.push_back(std::move(b));
        }
    }
    return out;
}

static bool xml_elf_is_eboot(const std::string& elf) {
    std::string e = lower_str(elf);
    return e.empty() || e == "eboot.bin" || e == "eboot";
}

// Persistent selection: lines "TitleID<TAB>Patch name"
static const char* kXmlSelPath = "/data/ps5_mod_env/xml_enabled.txt";

static std::set<std::string> xml_selection(const std::string& title_id) {
    std::set<std::string> sel;
    std::vector<uint8_t> raw;
    if (!read_file_bytes(kXmlSelPath, raw)) return sel;
    std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
    size_t pos = 0;
    while (pos < s.size()) {
        size_t nl = s.find('\n', pos);
        if (nl == std::string::npos) nl = s.size();
        std::string line = s.substr(pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t tab = line.find('\t');
        if (tab != std::string::npos && line.compare(0, tab, title_id) == 0) sel.insert(line.substr(tab + 1));
    }
    return sel;
}

bool Injector::xml_set_enabled(const std::string& title_id, const std::string& name, bool enabled,
                               std::string& err) {
    if (!xml_is_ps_title(title_id) || title_id.find('/') != std::string::npos || title_id.find('\t') != std::string::npos ||
        name.empty() || name.find('\t') != std::string::npos || name.find('\n') != std::string::npos) {
        err = "Invalid title id or patch name";
        return false;
    }
    std::vector<uint8_t> raw;
    std::string keep;
    if (read_file_bytes(kXmlSelPath, raw)) {
        std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
        size_t pos = 0;
        while (pos < s.size()) {
            size_t nl = s.find('\n', pos);
            if (nl == std::string::npos) nl = s.size();
            std::string line = s.substr(pos, nl - pos);
            pos = nl + 1;
            if (line.empty() || line == title_id + "\t" + name) continue;
            keep += line + "\n";
        }
    }
    if (enabled) keep += title_id + "\t" + name + "\n";
    mkdir("/data/ps5_mod_env", 0755);
    int fd = open(kXmlSelPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { err = "Cannot write selection file"; return false; }
    bool ok = write(fd, keep.data(), keep.size()) == static_cast<ssize_t>(keep.size());
    close(fd);
    if (!ok) err = "Short write to selection file";
    return ok;
}

std::string Injector::xml_list_json(const std::string& title_id, const std::string& app_ver) {
    auto blocks = xml_load_blocks(title_id);
    auto sel = xml_selection(title_id);
    std::string arr = "[";
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        bool vm = app_ver_list_matches(b.app_ver, app_ver);
        bool en = sel.count(b.name) || b.enabled_attr == "true";
        if (i) arr += ",";
        arr += "{\"name\":" + json_str(b.name) + ",\"title\":" + json_str(b.title) + ",\"note\":" + json_str(b.note) +
               ",\"author\":" + json_str(b.author) + ",\"app_ver\":" + json_str(b.app_ver) +
               ",\"app_elf\":" + json_str(b.app_elf) + ",\"lines\":" + std::to_string(b.lines) +
               ",\"matches_version\":" + (vm ? "true" : "false") + ",\"enabled\":" + (en ? "true" : "false") +
               ",\"file\":" + json_str(b.file) + "}";
    }
    return "{\"title_id\":" + json_str(title_id) + ",\"game_version\":" + json_str(app_ver) + ",\"patches\":" + arr + "]}";
}

bool Injector::load_xml_prospero(pid_t pid, const std::string& title_id, const std::vector<std::string>* names,
                                 size_t& applied_count, std::string& report_json,
                                 std::string& err_code, std::string& err_hint) {
    applied_count = 0;
    report_json = "{}";
    if (!xml_is_ps_title(title_id) || title_id.find('/') != std::string::npos || title_id.find("..") != std::string::npos) {
        err_code = "E_INVALID_ARG";
        err_hint = "Invalid Title ID";
        return false;
    }
    auto blocks = xml_load_blocks(title_id);
    if (blocks.empty()) {
        err_code = "E_FILE_NOT_FOUND";
        err_hint = "No XML patch file for " + title_id + " (looked in /data/user/patches/xml_prospero, xml_orbis, /data/patches/xml, /data/GoldHEN/patches/xml)";
        return false;
    }
    ProcInfo pi;
    std::string app_ver;
    uint64_t live_base = 0x400000;
    if (MemEngine::instance().get_process_info(pid, pi)) app_ver = pi.app_ver;
    uint64_t gb = MemEngine::instance().get_image_base(pid);
    if (gb) live_base = gb;

    auto sel = xml_selection(title_id);
    bool all = false;
    std::set<std::string> want;
    if (names) {
        for (const auto& n : *names) { if (n == "*") all = true; else want.insert(n); }
    }

    std::map<uint64_t, uint8_t> written;        // byte-level conflict detection across the selected patches
    std::string blocks_json = "[", conflicts_json = "[", errors_json = "[";
    size_t failed = 0, n_conf = 0, n_err = 0, n_blocks = 0;

    for (const auto& blk : blocks) {
        bool chosen = names ? (all || want.count(blk.name) > 0) : (sel.count(blk.name) > 0 || blk.enabled_attr == "true");
        if (!chosen) continue;
        if (!app_ver_list_matches(blk.app_ver, app_ver) || !xml_elf_is_eboot(blk.app_elf)) {
            if (names && !all) {
                if (n_err++) errors_json += ",";
                errors_json += json_str(blk.name + ": not for this game version/executable (AppVer=" + blk.app_ver + ", game=" + app_ver + ")");
            }
            continue;
        }
        size_t b_applied = 0, b_failed = 0;
        const std::string& body = blk.body;
        size_t pos = 0;
        while (pos < body.size()) {
            size_t l1 = body.find("<Line", pos), l2 = body.find("<PatchLine", pos);
            size_t at = std::min(l1, l2);
            if (at == std::string::npos) break;
            bool legacy = (at == l2);
            size_t end = body.find("/>", at);
            if (end == std::string::npos) break;
            std::string tag = body.substr(at, end - at);
            pos = end + 2;

            std::string type = lower_str(xml_attr(tag, "Type"));
            std::string addr_s = xml_unescape(xml_attr(tag, "Address"));
            std::string val_s = xml_unescape(xml_attr(tag, "Value"));
            auto fail = [&](const std::string& why) {
                ++b_failed;
                if (n_err++ < 40) { if (n_err > 1) errors_json += ","; errors_json += json_str(blk.name + " @" + addr_s + ": " + why); }
            };
            if (addr_s.empty() || (val_s.empty() && type != "mask_jump32")) { fail("missing Address/Value"); continue; }

            uint64_t site = 0;
            std::vector<uint8_t> new_b, orig_b;
            int64_t cave_size = 0;
            std::vector<uint8_t> cave_code;

            if (type == "mask" || type == "mask_jump32") {
                std::vector<uint8_t> pat, mask;
                std::string pat_s = addr_s;
                if (!parse_aob_string(pat_s, pat, mask)) { fail("bad pattern"); continue; }
                std::vector<ScanResult> found;
                std::string serr;
                if (!MemEngine::instance().scan_exact(pid, pat, mask, 1, true, found, serr) || found.empty()) { fail("pattern not found"); continue; }
                uint64_t off_u = 0;
                std::string offs = xml_attr(tag, "Offset");
                int64_t off = (!offs.empty() && xml_number(offs, true, off_u)) ? static_cast<int64_t>(off_u) : 0;
                site = found[0].addr + static_cast<uint64_t>(off);
                if (type == "mask") {
                    if (!xml_hex_bytes(val_s, new_b)) { fail("bad hex Value"); continue; }
                } else {
                    uint64_t sz = 5;
                    std::string szs = xml_attr(tag, "Size");
                    if (!szs.empty()) xml_number(szs, false, sz);
                    if (sz < 5 || sz > 64 || !xml_hex_bytes(val_s, cave_code)) { fail("bad Size/Value for mask_jump32"); continue; }
                    cave_size = static_cast<int64_t>(sz);
                }
            } else {
                uint64_t addr = 0;
                if (!xml_number(addr_s, false, addr)) { fail("bad Address"); continue; }
                if (legacy) {
                    site = live_base + addr;       // project exporter writes RVAs
                    if (!xml_hex_bytes(val_s, new_b)) { fail("bad hex Value"); continue; }
                    std::string o = xml_attr(tag, "Original");
                    if (!o.empty()) xml_hex_bytes(o, orig_b);
                } else {
                    site = live_base + (addr - blk.image_base);   // link-time VA -> live address
                    if (!xml_line_bytes(type, val_s, new_b)) { fail("unsupported Type/Value (" + type + ")"); continue; }
                }
            }

            if (type == "mask_jump32") {
                // cave: [Value][E9 rel32 -> site+Size]; site: E9 rel32 -> cave, padded with NOPs to Size
                uint64_t cave = 0;
                std::string ec2, eh2;
                if (!MemEngine::instance().alloc_trampoline_near(pid, 4096, site, cave, ec2, eh2)) { fail("cave alloc: " + eh2); continue; }
                int64_t d1 = static_cast<int64_t>(cave) - static_cast<int64_t>(site + 5);
                if (d1 > INT32_MAX || d1 < INT32_MIN) { fail("cave out of rel32 range"); continue; }
                std::vector<uint8_t> cc = cave_code;
                int64_t back = static_cast<int64_t>(site + static_cast<uint64_t>(cave_size)) - static_cast<int64_t>(cave + cc.size() + 5);
                cc.push_back(0xE9);
                int32_t b32 = static_cast<int32_t>(back);
                for (int k = 0; k < 4; ++k) cc.push_back(static_cast<uint8_t>(b32 >> (8 * k)));
                std::string werr;
                if (!MemEngine::instance().write_mem_raw(pid, cave, cc.data(), cc.size(), werr)) { fail("cave write: " + werr); continue; }
                new_b.assign(static_cast<size_t>(cave_size), 0x90);
                new_b[0] = 0xE9;
                int32_t j32 = static_cast<int32_t>(d1);
                for (int k = 0; k < 4; ++k) new_b[1 + k] = static_cast<uint8_t>(j32 >> (8 * k));
            }

            // byte-level conflict check against already applied patches of this load
            bool conflict = false;
            for (size_t k = 0; k < new_b.size() && !conflict; ++k) {
                auto it = written.find(site + k);
                if (it != written.end() && it->second != new_b[k]) conflict = true;
            }
            if (conflict) {
                ++b_failed;
                if (n_conf++) conflicts_json += ",";
                conflicts_json += json_str(blk.name + " @" + hex_u64(site) + " conflicts with a patch applied earlier (choose one of the alternatives)");
                continue;
            }

            PatchEntry pe;
            std::string ec, eh;
            if (apply_patch(pid, "xml:" + (blk.name.empty() ? title_id : blk.name), site, false, orig_b, new_b, "", 0, pe, ec, eh)) {
                for (size_t k = 0; k < new_b.size(); ++k) written[site + k] = new_b[k];
                ++b_applied;
            } else {
                fail(ec + ": " + eh);
            }
        }
        applied_count += b_applied;
        failed += b_failed;
        if (n_blocks++) blocks_json += ",";
        blocks_json += "{\"name\":" + json_str(blk.name) + ",\"applied\":" + std::to_string(b_applied) +
                       ",\"failed\":" + std::to_string(b_failed) + "}";
    }
    blocks_json += "]"; conflicts_json += "]"; errors_json += "]";
    report_json = "{\"applied\":" + std::to_string(applied_count) + ",\"failed\":" + std::to_string(failed) +
                  ",\"game_version\":" + json_str(app_ver) + ",\"patches\":" + blocks_json +
                  ",\"conflicts\":" + conflicts_json + ",\"errors\":" + errors_json + "}";
    LogHub::instance().push("daemon", "INFO", "XML patches " + title_id + ": applied=" + std::to_string(applied_count) +
                            " failed=" + std::to_string(failed) + " conflicts=" + std::to_string(n_conf));
    return true;
}

} // namespace ps5mod
