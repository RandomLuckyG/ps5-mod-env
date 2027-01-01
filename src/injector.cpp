#include "kmem_lock.hpp"
#include "injector.hpp"
#include "elf_validate.hpp"
#include "patch_parse.hpp"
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
using namespace patchp;

Injector& Injector::instance() {
    static Injector inst;
    return inst;
}

void Injector::start() {
    if (running_.exchange(true)) return;
    create_thread(&watchdog_tid_, watchdog_thread_fn, this, kBackgroundStackBytes);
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
    if (kdynlib_handle(pid, "libkernel.sprx", &lk_handle) != 0 &&
        kdynlib_handle(pid, "libkernel_sys.sprx", &lk_handle) != 0) {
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
    // 1. Validate everything BEFORE touching the game (see elf_validate.hpp, fuzzed under ASan/UBSan).
    elfv::Error verr;
    size_t elf_off = 0;
    if (!elfv::unwrap_fself(elf_bytes.data(), elf_bytes.size(), &elf_off, verr)) {
        err_code = verr.code;
        err_hint = verr.hint;
        return false;
    }
    elfv::Model model;
    if (!elfv::parse(elf_bytes.data() + elf_off, elf_bytes.size() - elf_off, model, verr)) {
        err_code = verr.code;
        err_hint = verr.hint;
        return false;
    }

    // 2. Allocate the private region in the game. From here until module_start has run, every failure
    //    releases it again; after module_start has run it is never freed (the plugin may own threads/hooks).
    uint64_t remote_base = 0;
    const size_t map_len = model.image.size();
    if (!MemEngine::instance().alloc_private_trampoline(pid, map_len, remote_base, err_code, err_hint)) {
        return false;
    }
    auto release_region = [&]() {
        std::string ferr;
        if (!MemEngine::instance().free_private_region(pid, remote_base, map_len, ferr)) {
            LogHub::instance().push("injector", "WARN", "Could not free plugin region after a failed load: " + ferr);
        }
    };

    // 3. Apply relocations to the local image (offsets and symbol indexes were validated)
    std::vector<uint8_t>& image = model.image;
    uint32_t lk_handle = 0;
    kdynlib_handle(pid, "libkernel.sprx", &lk_handle);
    std::string unresolved;
    for (const elfv::Reloc& r : model.relocs) {
        uint64_t val = 0;
        if (r.type == elfv::K_R_X86_64_RELATIVE) {
            val = remote_base + static_cast<uint64_t>(r.addend);
        } else {
            const elfv::Sym& sym = model.syms[r.sym];
            intptr_t resolved = 0;
            if (sym.defined) {  // defined inside the plugin itself
                resolved = static_cast<intptr_t>(remote_base + sym.value);
            } else {
                resolved = kdynlib_dlsym(pid, lk_handle, sym.name.c_str());
                if (resolved <= 0) resolved = kdynlib_resolve(pid, lk_handle, sym.name.c_str());
            }
            if (resolved <= 0) {
                unresolved += unresolved.empty() ? sym.name : std::string(", ") + sym.name;
                continue;
            }
            val = static_cast<uint64_t>(resolved) + static_cast<uint64_t>(r.addend);
        }
        memcpy(image.data() + r.offset, &val, 8);
    }
    if (!unresolved.empty()) {  // a null import would crash the game on first use
        release_region();
        err_code = "E_UNRESOLVED_IMPORT";
        err_hint = "Imports not found in libkernel: " + unresolved;
        return false;
    }

    std::string werr;
    if (!MemEngine::instance().write_mem_raw(pid, remote_base, image.data(), image.size(), werr)) {
        release_region();
        err_code = "E_MEM_WRITE";
        err_hint = werr;
        return false;
    }

    // 4. Run module_start. If the call itself fails we cannot know whether it started, so nothing is freed.
    uint64_t args[6] = {0, 0, 0, 0, 0, 0};
    uint64_t ret = 0;
    if (!MemEngine::instance().remote_call(pid, remote_base + model.entry, args, ret, err_code, err_hint)) {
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

bool Injector::inject_sprx(pid_t pid, const std::string& sprx_path, bool force_manual_map, bool system_only,
                           InjectedModule& out, std::string& err_code, std::string& err_hint, std::string& sce_error) {
    ProcInfo pi;
    if (!MemEngine::instance().get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }
    // A game that was just launched may need a moment to map libkernel and the eboot: wait up to 5 s, but only while
    // the process is still alive (a dead or zombie process never becomes ready).
    bool ready = check_loader_ready(pid, err_hint);
    for (int i = 0; !ready && i < 25 && MemEngine::instance().is_process_alive(pid); ++i) {
        usleep(200000);
        ready = check_loader_ready(pid, err_hint);
    }
    if (!ready) {
        err_code = "E_LOADER_NOT_READY";
        err_hint += " (process state: " + (MemEngine::instance().process_state(pid).empty() ? std::string("gone") : MemEngine::instance().process_state(pid)) + ")";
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
        if (kdynlib_handle(pid, "libkernel.sprx", &lk_handle) == 0 ||
            kdynlib_handle(pid, "libkernel_sys.sprx", &lk_handle) == 0) {
            intptr_t load_fn = kdynlib_dlsym(pid, lk_handle, "sceKernelLoadStartModule");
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
                        base_addr = static_cast<uint64_t>(kdynlib_mapbase_addr(pid, static_cast<uint32_t>(h)));
                        loaded = true;
                    } else {
                        sce_error = hex_u64(static_cast<uint32_t>(ret));
                    }
                }
            }
        }
    }

    if (!loaded && system_only) {
        err_code = "E_LOAD_MODULE";
        err_hint = sce_error.empty() ? std::string("sceKernelLoadStartModule could not be called in the game")
                                     : "sceKernelLoadStartModule returned " + sce_error;
        if (sce_error == "0x8002000d") err_hint += " (EACCES: the system loader refuses this location)";
        return false;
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
    uint64_t target_va = is_rva ? (base ? base + addr : 0) : addr;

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
                    matches = MemEngine::instance().read_mem(pid, target_va, cur.data(), cur.size(), rerr);   // needed to undo it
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
        {   // still in place: it must stay possible to undo it
            MutexGuard g(&mu_);
            for (auto& p : patches_) if (p.id == id) p.active = true;
        }
        err_code = "E_MEM_WRITE";
        err_hint = werr;
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Rolled back patch #" + std::to_string(id));
    return true;
}

void Injector::on_game_exited(pid_t pid) {
    MutexGuard g(&mu_);
    for (auto& p : patches_) {
        if (p.pid == pid) { p.active = false; p.probe_revert_at_ms = 0; }
    }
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
        } else {
            MutexGuard g(&mu_);
            for (auto& p : patches_) if (p.id == it->id) p.active = true;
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
        xml_split_blocks(xml, path, out);
    }
    return out;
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
    const std::string part = std::string(kXmlSelPath) + ".new";     // a full disk must not lose the whole selection
    int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { err = "Cannot write selection file"; return false; }
    bool ok = write(fd, keep.data(), keep.size()) == static_cast<ssize_t>(keep.size());
    ok = close(fd) == 0 && ok;
    ok = ok && rename(part.c_str(), kXmlSelPath) == 0;
    if (!ok) { err = "Could not write the selection file"; unlink(part.c_str()); }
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
    if (MemEngine::instance().get_process_info(pid, pi)) app_ver = pi.app_ver;
    // Never assume 0x400000 here: with ASLR on the game is somewhere else, and the lines would hit other bytes.
    const uint64_t live_base = MemEngine::instance().get_image_base(pid);
    if (live_base == 0) {
        err_code = "E_NO_IMAGE_BASE";
        err_hint = "The address at which the game is loaded is not known (still starting?). Nothing was written; try again.";
        return false;
    }

    auto sel = xml_selection(title_id);
    bool all = false;
    std::set<std::string> want;
    if (names) {
        for (const auto& n : *names) { if (n == "*") all = true; else want.insert(n); }
    }

    std::map<uint64_t, uint8_t> written;        // byte-level conflict detection across the selected patches
    std::string blocks_json = "[", conflicts_json = "[", errors_json = "[";
    size_t failed = 0, n_conf = 0, n_err = 0, n_blocks = 0;

    std::set<std::string> seen;
    for (const auto& blk : blocks) {
        bool chosen = names ? (all || want.count(blk.name) > 0) : (sel.count(blk.name) > 0 || blk.enabled_attr == "true");
        if (!chosen) continue;
        seen.insert(blk.name);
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
                    if (!o.empty() && !xml_hex_bytes(o, orig_b)) { fail("bad hex Original"); continue; }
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
    for (const auto& n : want) {
        if (seen.count(n)) continue;
        if (n_err++) errors_json += ",";
        errors_json += json_str(n + ": no patch with this name in the file");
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
