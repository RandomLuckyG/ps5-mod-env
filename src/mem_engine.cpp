#include "mem_engine.hpp"
#include "param_sfo.hpp"
#include "proc_state.hpp"
#include "hook_encode.hpp"
#include "x86_prologue.hpp"
#include "hook_policy.hpp"
#include "hook_state.hpp"
#include "hook_quiesce.hpp"
#include "patch_parse.hpp"
#include <sys/stat.h>
#include <dirent.h>
#include <sys/statvfs.h>
#include <set>
#include "safety.hpp"
#include "log_hub.hpp"

#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/proc.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <machine/reg.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>
#include <elf.h>
#include <math.h>

#include <pthread.h>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include "kmem_lock.hpp"

extern "C" {
struct __attribute__((packed)) ps5_app_info {
    uint32_t app_id;
    uint64_t unknown1;
    uint32_t app_type;
    char     title_id[10];
    char     unknown2[0x3c];
};
int sceKernelGetAppInfo(pid_t pid, ps5_app_info* info);
}

namespace ps5mod {

static pthread_once_t g_kmem_once = PTHREAD_ONCE_INIT;
static void kmem_init_once() { (void)KMemLock::mu(); }

static thread_local int g_pt_rc = 0;
static thread_local int g_pt_errno = 0;
static int ps5_ptrace(int request, pid_t pid, caddr_t addr, int data) {
    errno = 0;
    int rc = static_cast<int>(syscall(SYS_ptrace, request, pid, addr, data));
    g_pt_rc = rc;
    g_pt_errno = errno;
    return rc;
}
// "rc=.. errno=.. (text)": this firmware sometimes returns the error code instead of -1 + errno
static std::string ptrace_fail_text(const char* what) {
    int e = g_pt_errno ? g_pt_errno : (g_pt_rc > 0 ? g_pt_rc : 0);
    return std::string(what) + " failed: rc=" + std::to_string(g_pt_rc) + " errno=" + std::to_string(g_pt_errno) +
           " (" + (e ? strerror(e) : "no error code") + ")";
}

// After PT_ATTACH the target must report a stop. Never block forever: a target that does not stop is
// detached again and the caller reports E_PTRACE_TIMEOUT instead of hanging the daemon (and the game).
static bool wait_attach_stop(pid_t pid, int& status) {
    for (int i = 0; i < 2500; ++i) {           // ~5 s
        if (waitpid(pid, &status, WNOHANG) == pid) return true;
        if (i == 700) kill(pid, SIGSTOP);       // ask once more after ~1.4 s
        usleep(2000);
    }
    return false;
}

// Detaches and guarantees the target is left running. PT_DETACH fails if the target
// is not stopped, and a still-queued SIGSTOP would leave the game frozen.
static void detach_resume(pid_t pid) {
    for (int i = 0; i < 100; ++i) {
        if (ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0) == 0) break;
        if (errno == ESRCH && kill(pid, 0) != 0) return;
        kill(pid, SIGSTOP);
        usleep(5000);
        int st = 0;
        waitpid(pid, &st, WNOHANG);
    }
    kill(pid, SIGCONT);
}

// Stops a running traced target and consumes every queued SIGTRAP, calling on_trap for
// each. A trap delivered after detach would kill the game. Leaves the target stopped.
template <typename Fn>
static void stop_and_drain(pid_t pid, Fn on_trap) {
    int st = 0;
    bool running = true;
    for (int i = 0; i < 512; ++i) {
        if (running) {
            usleep(3000);
            if (waitpid(pid, &st, WNOHANG) != pid) {
                kill(pid, SIGSTOP);
                if (waitpid(pid, &st, 0) != pid) return;
            }
        }
        if (!WIFSTOPPED(st)) return;
        int sig = WSTOPSIG(st);
        if (sig == SIGSTOP) return;
        if (sig == SIGTRAP) on_trap();
        ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), sig == SIGTRAP ? 0 : sig);
        running = true;
    }
}

static const char* proc_state_name(int st) {
    switch (st) {
        case 1: return "START";
        case 2: return "RUN";
        case 3: return "SLEEP";
        case 4: return "STOP";
        case 5: return "ZOMB";
        case 6: return "WAIT";
        case 7: return "LOCK";
        default: return "UNKNOWN";
    }
}

// A game under the debugger for longer than this is a mistake in the request.
static constexpr uint32_t kMaxTraceMs = 120000;

static bool executable_at(const std::vector<VmaEntry>& vmas, uint64_t addr) {
    for (const auto& v : vmas) {
        if (addr >= v.start && addr < v.end) return (v.prot & KVME_PROT_EXEC) != 0;
    }
    return false;
}

MemEngine& MemEngine::instance() {
    static MemEngine inst;
    return inst;
}

void MemEngine::start() {
    if (running_.exchange(true)) return;
    create_thread(&freeze_tid_, freeze_thread_fn, this, kBackgroundStackBytes);
}

void MemEngine::stop() {
    scan_cleanup_dir();  // delete any scan snapshot file
    if (!running_.exchange(false)) return;
    pthread_join(freeze_tid_, nullptr);
}

void* MemEngine::freeze_thread_fn(void* arg) {
    static_cast<MemEngine*>(arg)->freeze_loop();
    return nullptr;
}

void MemEngine::freeze_loop() {
    while (running_.load()) {
        std::vector<FreezeEntry> snap;
        {
            MutexGuard g(&freeze_mu_);
            snap = freezes_;
        }
        pid_t checked = -1;
        bool alive = false;
        for (const auto& f : snap) {
            if (!f.active || f.bytes.empty()) continue;
            if (f.pid != checked) { checked = f.pid; alive = is_process_alive(f.pid); }   // walks the process table: once a round
            if (!alive) continue;
            std::string err;
            write_mem_raw(f.pid, f.addr, f.bytes.data(), f.bytes.size(), err);
        }
        usleep(20000); // 20ms freeze tick
    }
}

std::string MemEngine::read_app_version(const std::string& title_id) const {
    if (title_id.empty()) return "";
    auto slurp = [](const std::string& path) {
        std::string content;
        int fd = open(path.c_str(), O_RDONLY);
        if (fd < 0) return content;
        char buf[1024];
        ssize_t n;
        while (content.size() < 65536 && (n = read(fd, buf, sizeof(buf))) > 0) {
            content.append(buf, static_cast<size_t>(n));
        }
        close(fd);
        return content;
    };
    const std::string content = slurp("/user/appmeta/" + title_id + "/param.json");
    JsonVal root;
    if (parse_json(content, root) && root.type == JsonVal::Object) {
        std::string ver = root.str("contentVersion", "");
        if (!ver.empty()) return ver;
        ver = root.str("masterVersion", "");
        if (!ver.empty()) return ver;
    }
    // PS4 titles (CUSA) describe themselves in param.sfo
    for (const std::string& path : {"/user/appmeta/" + title_id + "/param.sfo",
                                    "/system_data/priv/appmeta/" + title_id + "/param.sfo",
                                    "/mnt/sandbox/" + title_id + "_000/app0/sce_sys/param.sfo"}) {
        const std::string sfo = slurp(path);
        std::string ver = sfo_string(sfo, "APP_VER");
        if (ver.empty()) ver = sfo_string(sfo, "VERSION");
        if (!ver.empty()) return ver;
    }
    return "";
}

std::vector<ProcInfo> MemEngine::list_processes() const {
    std::vector<ProcInfo> out;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    if (sysctl(mib, 4, nullptr, &sz, nullptr, 0) != 0 || sz == 0) return out;
    std::vector<uint8_t> buf(sz + 4096);
    size_t actual = buf.size();
    if (sysctl(mib, 4, buf.data(), &actual, nullptr, 0) != 0) return out;

    size_t off = 0;
    while (off + sizeof(int) <= actual) {
        auto* ki = reinterpret_cast<const struct kinfo_proc*>(buf.data() + off);
        if (ki->ki_structsize <= 0) break;
        ProcInfo pi;
        pi.pid = ki->ki_pid;
        pi.ppid = ki->ki_ppid;
        pi.comm = ki->ki_comm;
        pi.state = proc_state_name(ki->ki_stat);
        pi.rss_bytes = static_cast<uint64_t>(ki->ki_rssize) * PAGE_SIZE;
        pi.vsize_bytes = static_cast<uint64_t>(ki->ki_size);

        ps5_app_info ai{};
        if (sceKernelGetAppInfo(pi.pid, &ai) == 0) {
            pi.app_id = ai.app_id;
            char tid[11];
            memcpy(tid, ai.title_id, 10);
            tid[10] = '\0';
            pi.title_id = tid;
        }
        out.push_back(std::move(pi));
        off += static_cast<size_t>(ki->ki_structsize);
    }
    return out;
}

bool MemEngine::get_process_info(pid_t pid, ProcInfo& out) const {
    auto procs = list_processes();
    for (auto& p : procs) {
        if (p.pid == pid) {
            p.image_base = get_image_base(p.pid, &p.image_size);
            if (!p.title_id.empty()) {
                p.app_ver = read_app_version(p.title_id);
            }
            out = std::move(p);
            return true;
        }
    }
    return false;
}

bool MemEngine::get_active_game(ProcInfo& out) const {
    auto procs = list_processes();
    // Prefer running PPSA* / CUSA* with largest RSS (main game eboot.bin)
    const ProcInfo* best = nullptr;
    for (const auto& p : procs) {
        if (!SafetyGuard::instance().is_game_process(p.title_id)) continue;
        if (p.state == "ZOMB") continue;  // an exited game that is not reaped yet is not the active game
        if (!best || p.rss_bytes > best->rss_bytes) {
            best = &p;
        }
    }
    if (!best) return false;
    out = *best;
    out.image_base = get_image_base(out.pid, &out.image_size);
    out.app_ver = read_app_version(out.title_id);
    return true;
}

std::string MemEngine::process_state(pid_t pid) const {
    if (pid <= 0) return "";
    // KERN_PROC_PID did not answer on a console (tested 2026-12-23: every live game looked gone), so use the same
    // whole-table sysctl as list_processes, without its per-process app-info calls.
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    if (sysctl(mib, 4, nullptr, &sz, nullptr, 0) != 0 || sz == 0) return "";
    std::vector<uint8_t> buf(sz + 4096);
    size_t actual = buf.size();
    if (sysctl(mib, 4, buf.data(), &actual, nullptr, 0) != 0) return "";
    size_t off = 0;
    while (off + sizeof(int) <= actual) {
        auto* ki = reinterpret_cast<const struct kinfo_proc*>(buf.data() + off);
        if (ki->ki_structsize <= 0) break;
        if (ki->ki_pid == pid) return proc_state_name(ki->ki_stat);
        off += static_cast<size_t>(ki->ki_structsize);
    }
    return "";
}

bool MemEngine::is_process_alive(pid_t pid) const {
    if (pid <= 0) return false;
    // kill(pid, 0) also succeeds for a zombie (exited, not yet reaped): such a process has no memory or libraries left
    // and must not count as alive, or injection and "active game" would target a dead process.
    auto look = [&] { return (kill(pid, 0) == 0 || errno == EPERM) && proc_state_is_alive(process_state(pid)); };
    if (look()) return true;
    // Without its capabilities the daemon sees no other process: put them back and look again before a game counts as gone
    return KMemLock::check_now() && look();
}

std::vector<VmaEntry> MemEngine::get_vm_map(pid_t pid) const {
    std::vector<VmaEntry> out;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid};
    size_t sz = 0;
    if (sysctl(mib, 4, nullptr, &sz, nullptr, 0) != 0 || sz == 0) return out;
    std::vector<uint8_t> buf(sz + 8192);
    size_t actual = buf.size();
    if (sysctl(mib, 4, buf.data(), &actual, nullptr, 0) != 0) return out;

    size_t off = 0;
    while (off + sizeof(int) <= actual) {
        auto* kve = reinterpret_cast<const struct kinfo_vmentry*>(buf.data() + off);
        if (kve->kve_structsize <= 0) break;
        VmaEntry v;
        v.start = kve->kve_start;
        v.end = kve->kve_end;
        v.offset = kve->kve_offset;
        v.prot = kve->kve_protection;
        v.flags = kve->kve_flags;
        v.type = kve->kve_type;
        if (static_cast<size_t>(kve->kve_structsize) > offsetof(struct kinfo_vmentry, kve_path)) {
            size_t max_name = static_cast<size_t>(kve->kve_structsize) - offsetof(struct kinfo_vmentry, kve_path);
            size_t nlen = strnlen(kve->kve_path, max_name);
            v.name.assign(kve->kve_path, nlen);
        }
        out.push_back(std::move(v));
        off += static_cast<size_t>(kve->kve_structsize);
    }
    return out;
}

std::string MemEngine::list_modules_json(pid_t pid) const {
    struct ModItem {
        std::string name;
        uint32_t handle;
        uint64_t base;
        uint64_t size;
        int prot;
    };
    std::vector<ModItem> mods;
    std::unordered_map<uint64_t, size_t> by_base;

    // 1. Resolve known PS5 executable & system SPRX modules via kernel_dynlib_handle
    static const char* kKnownMods[] = {
        "eboot.bin", "libkernel.sprx", "libkernel_sys.sprx", "libkernel_web.sprx",
        "libSceLibcInternal.sprx", "libScePad.sprx", "libSceVideoOut.sprx",
        "libSceAgc.sprx", "libSceAgcDriver.sprx", "libSceGnmDriver.sprx",
        "libSceSystemService.sprx", "libSceAudioOut.sprx", "libSceSaveData.sprx",
        "libSceNet.sprx", "libSceHttp.sprx", "libSceScreenShot.sprx",
        "libSceUserService.sprx", "libSceSysmodule.sprx"
    };
    for (const char* mname : kKnownMods) {
        uint32_t h = 0;
        if (kdynlib_handle(pid, mname, &h) == 0) {
            intptr_t b = kdynlib_mapbase_addr(pid, h);
            if (b > 0) {
                uint64_t base = static_cast<uint64_t>(b);
                if (by_base.find(base) == by_base.end()) {
                    by_base[base] = mods.size();
                    mods.push_back({mname, h, base, 0, KVME_PROT_EXEC});
                }
            }
        }
    }

    // 2. Match sizes from VM_MAP and include any remaining executable/named module VMAs
    auto vmas = get_vm_map(pid);
    size_t exec_idx = 0;
    for (const auto& v : vmas) {
        auto it = by_base.find(v.start);
        if (it != by_base.end()) {
            mods[it->second].size = v.end - v.start;
            mods[it->second].prot = v.prot;
            continue;
        }
        if ((v.prot & KVME_PROT_EXEC) && (v.end - v.start) >= 65536 && mods.size() < 64) {
            std::string label = !v.name.empty() ? v.name : ("exec_mod_" + std::to_string(exec_idx++));
            by_base[v.start] = mods.size();
            mods.push_back({label, 0, v.start, v.end - v.start, v.prot});
        }
    }

    std::string arr = "[";
    for (size_t i = 0; i < mods.size(); ++i) {
        if (i) arr += ",";
        arr += "{\"name\":" + json_str(mods[i].name) +
               ",\"handle\":" + std::to_string(mods[i].handle) +
               ",\"base\":" + json_str(hex_u64(mods[i].base)) +
               ",\"size\":" + std::to_string(mods[i].size) +
               ",\"prot\":" + std::to_string(mods[i].prot) + "}";
    }
    arr += "]";
    return arr;
}

bool MemEngine::resolve_module_symbol(pid_t pid, const std::string& mod_name, const std::string& sym,
                                      bool is_nid, uint64_t& addr_out, std::string& err) const {
    uint32_t handle = 0;
    if (kdynlib_handle(pid, mod_name.c_str(), &handle) != 0) {
        err = "Module not loaded in PID " + std::to_string(pid) + ": " + mod_name;
        return false;
    }
    intptr_t res = is_nid ? kdynlib_resolve(pid, handle, sym.c_str())
                          : kdynlib_dlsym(pid, handle, sym.c_str());
    if (res <= 0 && !is_nid) {
        res = kdynlib_resolve(pid, handle, sym.c_str());
    }
    if (res <= 0) {
        err = "Symbol/NID not found in " + mod_name + ": " + sym;
        return false;
    }
    addr_out = static_cast<uint64_t>(res);
    return true;
}

std::string MemEngine::dissect_struct_json(pid_t pid, uint64_t addr, size_t size, bool diff_prev,
                                           bool& ok_out, std::string& err_out) {
    if (size == 0) size = 256;
    if (size > 4096) size = 4096;
    std::vector<uint8_t> buf(size);
    if (!read_mem(pid, addr, buf.data(), size, err_out)) {
        ok_out = false;
        return "{}";
    }

    uint64_t img_base = 0, img_size = 0;
    img_base = get_image_base(pid, &img_size);
    auto vmas = get_vm_map(pid);

    auto classify_ptr = [&](uint64_t p) -> const char* {
        if (p < 0x100000ULL || (p & 3ULL) != 0) return nullptr;
        if (img_base && p >= img_base && p < img_base + img_size) return "eboot_ptr";
        for (const auto& v : vmas) {
            if (p >= v.start && p < v.end) {
                return (v.prot & KVME_PROT_EXEC) ? "code_ptr" : "heap_ptr";
            }
        }
        return nullptr;
    };

    std::vector<uint8_t> prev;
    bool has_prev = false;
    {
        MutexGuard g(&dissect_mu_);
        if (diff_prev && last_dissect_addr_ == addr && last_dissect_bytes_.size() == size) {
            prev = last_dissect_bytes_;
            has_prev = true;
        }
        last_dissect_addr_ = addr;
        last_dissect_bytes_ = buf;
    }

    std::string arr = "[";
    bool first = true;
    size_t emitted = 0;

    if (has_prev) {
        // Ultra-compact diff mode: emit ONLY changed 4-byte slots
        for (size_t off = 0; off + 4 <= size && emitted < 64; off += 4) {
            if (memcmp(buf.data() + off, prev.data() + off, 4) == 0) continue;
            int32_t old_i, new_i;
            float old_f, new_f;
            memcpy(&old_i, prev.data() + off, 4);
            memcpy(&new_i, buf.data() + off, 4);
            memcpy(&old_f, prev.data() + off, 4);
            memcpy(&new_f, buf.data() + off, 4);
            if (!first) arr += ",";
            first = false;
            ++emitted;
            arr += "{\"off\":" + json_str(hex_u64(off)) +
                   ",\"old_i32\":" + std::to_string(old_i) +
                   ",\"new_i32\":" + std::to_string(new_i);
            if (isfinite(old_f) && isfinite(new_f) && fabs(new_f) < 1e7f) {
                arr += ",\"old_f32\":" + json_float(old_f) + ",\"new_f32\":" + json_float(new_f);
            }
            arr += "}";
        }
    } else {
        // Compact auto-classified non-zero fields
        size_t off = 0;
        while (off + 4 <= size && emitted < 80) {
            if (off + 8 <= size && (off % 8 == 0)) {
                uint64_t q = 0;
                memcpy(&q, buf.data() + off, 8);
                const char* pkind = classify_ptr(q);
                if (pkind) {
                    if (!first) arr += ",";
                    first = false;
                    ++emitted;
                    arr += "{\"off\":" + json_str(hex_u64(off)) +
                           ",\"type\":" + json_str(off == 0 && strcmp(pkind, "eboot_ptr") == 0 ? "vtable" : pkind) +
                           ",\"val\":" + json_str(hex_u64(q));
                    if (img_base && q >= img_base && q < img_base + img_size) {
                        arr += ",\"rva\":" + json_str(hex_u64(q - img_base));
                    }
                    arr += "}";
                    off += 8;
                    continue;
                }
            }
            uint32_t u = 0;
            memcpy(&u, buf.data() + off, 4);
            if (u != 0) {
                int32_t iv = static_cast<int32_t>(u);
                float fv = 0.0f;
                memcpy(&fv, &u, 4);
                bool plausible_float = isfinite(fv) && ((fabs(fv) >= 0.001f && fabs(fv) <= 1000000.0f));
                if (!first) arr += ",";
                first = false;
                ++emitted;
                arr += "{\"off\":" + json_str(hex_u64(off)) +
                       ",\"i32\":" + std::to_string(iv);
                if (plausible_float) {
                    char fb[32];
                    snprintf(fb, sizeof(fb), ",\"f32\":%.4f", fv);
                    arr += fb;
                }
                arr += "}";
            }
            off += 4;
        }
    }
    arr += "]";
    ok_out = true;
    return "{\"addr\":" + json_str(hex_u64(addr)) +
           ",\"size\":" + std::to_string(size) +
           ",\"diff_mode\":" + std::string(has_prev ? "true" : "false") +
           ",\"field_count\":" + std::to_string(emitted) +
           ",\"fields\":" + arr + "}";
}

uint64_t MemEngine::get_image_base(pid_t pid, uint64_t* size_out) const {
    uint32_t handle = 0;
    if (kdynlib_handle(pid, "eboot.bin", &handle) == 0) {
        intptr_t base = kdynlib_mapbase_addr(pid, handle);
        if (base > 0) {
            if (size_out) {
                auto vmas = get_vm_map(pid);
                uint64_t max_end = static_cast<uint64_t>(base);
                for (const auto& v : vmas) {
                    if (v.start >= static_cast<uint64_t>(base) &&
                        (v.name.find("eboot.bin") != std::string::npos || v.start == max_end)) {
                        if (v.end > max_end) max_end = v.end;
                    }
                }
                *size_out = max_end - static_cast<uint64_t>(base);
            }
            return static_cast<uint64_t>(base);
        }
    }

    // Fallback: first executable eboot.bin VMA
    auto vmas = get_vm_map(pid);
    for (const auto& v : vmas) {
        if ((v.prot & KVME_PROT_EXEC) &&
            (v.name.find("eboot.bin") != std::string::npos || v.name == "executable")) {
            if (size_out) *size_out = v.end - v.start;
            return v.start;
        }
    }
    for (const auto& v : vmas) {
        if (v.prot & KVME_PROT_EXEC) {
            if (size_out) *size_out = v.end - v.start;
            return v.start;
        }
    }
    if (size_out) *size_out = 0;
    return 0;
}

uint64_t MemEngine::resolve_addr(pid_t pid, uint64_t addr, bool is_rva) const {
    if (!is_rva) return addr;
    const uint64_t base = get_image_base(pid);
    return base ? base + addr : 0;   // 0 is never mapped, so the caller's read or write is refused
}

// Direct-memory / device mappings (VM type 4 DEVICE, 5 PHYS, 7 SG, 8 MGTDEVICE): a kernel copy of
// one of these pages can block forever and wedge the daemon (seen on GTA VI and Wukong). Plain reads
// refuse them unless the caller opts in; the scanners already filter regions themselves.
static thread_local bool g_device_reads_ok = false;
static thread_local bool g_scan_no_fallback = false;
static thread_local bool g_scan_include_image = false;  // opt-in: scan huge executable images live
static thread_local uint64_t g_scan_skipped_image = 0;
void MemEngine::set_scan_include_image(bool on) { g_scan_include_image = on; g_scan_skipped_image = 0; }
uint64_t MemEngine::scan_skipped_image_bytes() { return g_scan_skipped_image; }
static thread_local uint64_t g_scan_lo = 0, g_scan_hi = ~0ULL;  // optional address window for a scan
void MemEngine::set_scan_range(uint64_t lo, uint64_t hi) { g_scan_lo = lo; g_scan_hi = hi ? hi : ~0ULL; }
struct DeviceReadsScope {
    bool prev;
    bool prev_nf;
    explicit DeviceReadsScope(bool on) : prev(g_device_reads_ok), prev_nf(g_scan_no_fallback) {
        g_device_reads_ok = on || prev;
        g_scan_no_fallback = true;
    }
    ~DeviceReadsScope() { g_device_reads_ok = prev; g_scan_no_fallback = prev_nf; }
};
bool MemEngine::address_in_device_vma(pid_t pid, uint64_t addr, uint64_t len) const {
    struct Cache { pid_t pid = 0; uint64_t t = 0; std::vector<VmaEntry> v; };
    static thread_local Cache c;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = static_cast<uint64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
    if (c.pid != pid || now - c.t > 1500) { c.v = get_vm_map(pid); c.pid = pid; c.t = now; }
    for (const auto& v : c.v) {
        if (addr < v.end && addr + len > v.start && (v.type == 4 || v.type == 5 || v.type == 7 || v.type == 8)) return true;
    }
    return false;
}

// False when the first or the last byte of the range is not mapped; true when the map itself cannot be read.
bool MemEngine::range_mapped(pid_t pid, uint64_t addr, size_t len) const {
    bool first = false, last = false;
    const auto vmas = get_vm_map(pid);
    for (const auto& v : vmas) {
        first = first || (addr >= v.start && addr < v.end);
        last = last || (addr + len - 1 >= v.start && addr + len - 1 < v.end);
    }
    return vmas.empty() || (first && last);
}

// The kernel answers a read of an address that is not mapped with success and zeros (seen on 13.60). Only such a result is
// checked against the memory map, so normal reads cost nothing. Scans walk the map itself and need no check.
bool MemEngine::read_mem(pid_t pid, uint64_t addr, void* out, size_t len, std::string& err) const {
    if (!read_mem_raw(pid, addr, out, len, err)) return false;
    const uint8_t* p = static_cast<const uint8_t*>(out);
    if (len == 0 || g_scan_no_fallback || p[0] != 0 || memcmp(p, p + 1, len - 1) != 0 || range_mapped(pid, addr, len)) return true;
    err = "Nothing is mapped at " + hex_u64(addr) + " (" + std::to_string(len) + " bytes)";
    return false;
}

bool MemEngine::read_mem_raw(pid_t pid, uint64_t addr, void* out, size_t len, std::string& err) const {
    if (len == 0) return true;
    if (!g_device_reads_ok && address_in_device_vma(pid, addr, len)) {
        err = "Refused: " + hex_u64(addr) + " is in a direct-memory (device) mapping; reading it can hang the console. "
              "Pass allow_device=true only if you accept that risk.";
        return false;
    }
    if (!is_process_alive(pid)) {
        err = "Target process is not alive";
        return false;
    }

    pthread_once(&g_kmem_once, kmem_init_once);
    KMemLock kmem_lock;
    // Primary: kernel mdbg_copyout (handles XOM pages safely without triggering SIGSEGV)
    if (mdbg_copyout(pid, static_cast<intptr_t>(addr), out, len) == 0) {
        return true;
    }
    // Scanners read hundreds of MB and hit unreadable holes constantly. The kernel_mprotect / proc_copyout
    // fallbacks below change the game's page protections and left ptrace unusable (PT_ATTACH EPERM) after a
    // scan, so a scan skips the chunk instead.
    if (g_scan_no_fallback) {
        err = "unreadable at " + hex_u64(addr);
        return false;
    }

    // XOM fallback: ensure PROT_READ | PROT_EXEC on execute-only pages, then retry mdbg_copyout
    int orig_prot = kernel_get_vmem_protection(pid, static_cast<intptr_t>(addr), len);
    if (orig_prot >= 0 && (orig_prot & PROT_EXEC) && !(orig_prot & PROT_READ)) {
        uint64_t page_start = addr & ~0x3FFFULL;
        size_t page_len = ((addr + len - page_start + 0x3FFFULL) & ~0x3FFFULL);
        kernel_mprotect(pid, static_cast<intptr_t>(page_start), page_len, orig_prot | PROT_READ);
        const bool read_ok = mdbg_copyout(pid, static_cast<intptr_t>(addr), out, len) == 0;
        // Put the page back exactly as it was (execute-only): the temporary PROT_READ must not outlive the read.
        kernel_mprotect(pid, static_cast<intptr_t>(page_start), page_len, orig_prot);
        if (read_ok) {
            return true;
        }
    }

    // Secondary fallback: kernel_proc_copyout
    if (kernel_proc_copyout(pid, static_cast<intptr_t>(addr), out, len) == 0) {
        return true;
    }

    err = "XOM-safe memory read failed at " + hex_u64(addr) + " len=" + std::to_string(len);
    return false;
}

bool MemEngine::write_mem_raw(pid_t pid, uint64_t addr, const void* data, size_t len, std::string& err) {
    if (len == 0) return true;
    if (!is_process_alive(pid)) {
        err = "Target process is not alive";
        return false;
    }

    pthread_once(&g_kmem_once, kmem_init_once);
    KMemLock kmem_lock;
    // Try mdbg_copyin first (kernel bypasses user write protection)
    if (mdbg_copyin(pid, data, static_cast<intptr_t>(addr), len) == 0) {
        return true;
    }

    // Temporarily add PROT_WRITE on code/RO pages, write, then restore protection
    int orig_prot = kernel_get_vmem_protection(pid, static_cast<intptr_t>(addr), len);
    uint64_t page_start = addr & ~0x3FFFULL;
    size_t page_len = ((addr + len - page_start + 0x3FFFULL) & ~0x3FFFULL);
    bool changed_prot = false;
    if (orig_prot >= 0 && !(orig_prot & PROT_WRITE)) {
        if (kernel_mprotect(pid, static_cast<intptr_t>(page_start), page_len,
                            orig_prot | PROT_READ | PROT_WRITE) == 0) {
            changed_prot = true;
        }
    }

    bool ok = (mdbg_copyin(pid, data, static_cast<intptr_t>(addr), len) == 0) ||
              (kernel_proc_copyin(pid, data, static_cast<intptr_t>(addr), len) == 0);

    if (changed_prot) {
        kernel_mprotect(pid, static_cast<intptr_t>(page_start), page_len, orig_prot);   // exactly the old protection
    }

    if (!ok) {
        err = "Memory write failed at " + hex_u64(addr) + " len=" + std::to_string(len);
    }
    return ok;
}

bool MemEngine::write_code_quiesced(pid_t pid, uint64_t addr, const void* data, size_t len, std::string& err) {
    MutexGuard g(&wp_mu_);
    for (int attempt = 0; attempt < 25; ++attempt) {
        if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
            LogHub::instance().push("daemon", "WARN", "Code write at " + hex_u64(addr) + ": game threads could not be stopped (" +
                                    ptrace_fail_text("PT_ATTACH") + "), writing without stopping them");
            return write_mem_raw(pid, addr, data, len, err);
        }
        int status = 0;
        if (!wait_attach_stop(pid, status)) {
            ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
            kill(pid, SIGCONT);
            LogHub::instance().push("daemon", "WARN", "Code write at " + hex_u64(addr) + ": game did not stop, writing without stopping it");
            return write_mem_raw(pid, addr, data, len, err);
        }
        int num = ps5_ptrace(PT_GETNUMLWPS, pid, nullptr, 0);
        std::vector<lwpid_t> lwps(num > 0 ? static_cast<size_t>(num) : 0);
        if (num > 0) ps5_ptrace(PT_GETLWPLIST, pid, reinterpret_cast<caddr_t>(lwps.data()), num);
        std::vector<uint64_t> rips;
        for (lwpid_t t : lwps) {
            struct reg regs{};
            if (ps5_ptrace(PT_GETREGS, t, reinterpret_cast<caddr_t>(&regs), 0) == 0) rips.push_back(static_cast<uint64_t>(regs.r_rip));
        }
        if (!hookquiesce::rip_inside_patch(rips, addr, len)) {
            bool ok = write_mem_raw(pid, addr, data, len, err);
            detach_resume(pid);
            return ok;
        }
        detach_resume(pid);   // a thread is inside the bytes: let it run on and look again
        usleep(3000);
    }
    err = "a game thread kept running inside the bytes to patch; nothing was written";
    return false;
}

bool MemEngine::write_mem(pid_t pid, uint64_t addr, const void* data, size_t len,
                          std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID " + std::to_string(pid) + " not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }
    if (len && !range_mapped(pid, addr, len)) {
        err_code = "E_MEM_WRITE";
        err_hint = "Nothing is mapped at " + hex_u64(addr) + " (" + std::to_string(len) + " bytes)";
        return false;
    }
    std::string bpath;
    SafetyGuard::instance().ensure_first_write_backup(pi.title_id, bpath);

    std::string werr;
    if (!write_mem_raw(pid, addr, data, len, werr)) {
        err_code = "E_MEM_WRITE";
        err_hint = werr;
        return false;
    }
    return true;
}

bool MemEngine::dump_eboot(pid_t pid, uint64_t& base_out, uint64_t& size_out,
                           const DumpSink& sink, std::string& err) const {
    uint64_t img_size = 0;
    base_out = get_image_base(pid, &img_size);
    size_out = img_size;
    if (base_out == 0 || img_size == 0) {
        err = "Could not resolve the eboot.bin image";
        return false;
    }
    if (!sink) return true;  // size query only

    auto vmas = get_vm_map(pid);
    const size_t kChunk = 1024 * 1024;
    std::vector<uint8_t> buf(kChunk);
    for (uint64_t off = 0; off < img_size; off += kChunk) {
        size_t n = static_cast<size_t>(std::min<uint64_t>(kChunk, img_size - off));
        uint64_t lo = base_out + off, hi = lo + n;
        memset(buf.data(), 0, n);  // gaps and unreadable pages stay zero: offsets stay RVAs
        for (const auto& v : vmas) {
            uint64_t from = std::max(lo, v.start), to = std::min(hi, v.end);
            if (from >= to) continue;
            std::string rerr;
            read_mem(pid, from, buf.data() + (from - lo), static_cast<size_t>(to - from), rerr);
        }
        if (!sink(buf.data(), n)) {
            err = "Receiver went away";
            return false;
        }
    }
    return true;
}

uint64_t MemEngine::add_freeze(pid_t pid, uint64_t addr, const std::vector<uint8_t>& bytes,
                               std::string& err_code, std::string& err_hint) {
    if (!write_mem(pid, addr, bytes.data(), bytes.size(), err_code, err_hint)) {
        return 0;
    }
    MutexGuard g(&freeze_mu_);
    FreezeEntry fe;
    fe.id = next_freeze_id_++;
    fe.pid = pid;
    fe.addr = addr;
    fe.bytes = bytes;
    fe.active = true;
    freezes_.push_back(std::move(fe));
    return freezes_.back().id;
}

bool MemEngine::remove_freeze(uint64_t id) {
    MutexGuard g(&freeze_mu_);
    for (auto it = freezes_.begin(); it != freezes_.end(); ++it) {
        if (it->id == id) {
            freezes_.erase(it);
            return true;
        }
    }
    return false;
}

void MemEngine::clear_freezes(pid_t pid) {
    MutexGuard g(&freeze_mu_);
    if (pid < 0) {
        freezes_.clear();
        return;
    }
    freezes_.erase(std::remove_if(freezes_.begin(), freezes_.end(),
                   [pid](const FreezeEntry& f) { return f.pid == pid; }),
                   freezes_.end());
}

void MemEngine::on_game_exited(pid_t pid) {
    clear_freezes(pid);
    MutexGuard g(&hook_mu_);
    for (auto& h : hooks_) if (h.pid == pid) h.active = false;
}

std::vector<FreezeEntry> MemEngine::list_freezes() const {
    MutexGuard g(&freeze_mu_);
    return freezes_;
}

bool MemEngine::set_device_reads(bool on) { g_device_reads_ok = on; return true; }
bool MemEngine::is_scannable_vma(const VmaEntry& v, bool skip_gpu, bool include_device) {
    if (v.end <= v.start) return false;
    if (!(v.prot & (KVME_PROT_READ | KVME_PROT_EXEC))) return false;
    if (skip_gpu) {
        // KVME_TYPE_DEVICE is how games map their direct memory (most of their data). Reading it worked on
        // a small PS4 title but a full value scan of it on a 5 GB PS5 title hung the daemon and then the
        // console, so it is opt-in (include_device) and never part of the default scan.
        if (v.type == KVME_TYPE_PHYS || v.type == KVME_TYPE_SG || v.type == KVME_TYPE_MGTDEVICE ||
            (v.type == KVME_TYPE_DEVICE && !include_device)) {
            return false;
        }
        if (v.name.find("gpu") != std::string::npos ||
            v.name.find("dmem") != std::string::npos ||
            v.name.find("garlic") != std::string::npos ||
            v.name.find("onion") != std::string::npos) {
            return false;
        }
    }
    return true;
}

bool MemEngine::scan_exact(pid_t pid, const std::vector<uint8_t>& pattern, const std::vector<uint8_t>& mask,
                           size_t max_results, bool skip_gpu_vma, std::vector<ScanResult>& out, std::string& err,
                           bool include_device) {
    out.clear();
    DeviceReadsScope dev_scope(true);  // regions are filtered by is_scannable_vma below
    if (pattern.empty() || pattern.size() != mask.size()) {
        err = "Invalid pattern/mask";
        return false;
    }
    uint64_t base = get_image_base(pid);
    auto vmas = get_vm_map(pid);
    const size_t kChunk = 256 * 1024;
    std::vector<uint8_t> buf(kChunk + pattern.size());

    for (const auto& v : vmas) {
        if (!is_scannable_vma(v, skip_gpu_vma, include_device)) continue;
        if (v.end <= g_scan_lo || v.start >= g_scan_hi) continue;
        // A live scan of a huge executable image (a 280 MB game eboot) wedged the daemon and left the game
        // un-attachable on two PS5 titles. Search a dump of the image on the host instead, or pass an
        // address window (start/end) or include_image=true to accept the risk.
        const bool windowed = (g_scan_lo != 0 || g_scan_hi != ~0ULL);
        if (!g_scan_include_image && !windowed && (v.prot & KVME_PROT_EXEC) && (v.end - v.start) > (32ULL << 20)) {
            g_scan_skipped_image += v.end - v.start;
            continue;
        }
        const uint64_t v_lo = std::max<uint64_t>(v.start, g_scan_lo), v_hi = std::min<uint64_t>(v.end, g_scan_hi);
        for (uint64_t cur = v_lo; cur < v_hi && out.size() < max_results; cur += kChunk) {
            size_t to_read = static_cast<size_t>(std::min<uint64_t>(kChunk + pattern.size() - 1, v_hi - cur));
            if (to_read < pattern.size()) break;
            std::string rerr;
            if (!read_mem(pid, cur, buf.data(), to_read, rerr)) continue;
            size_t limit = to_read - pattern.size() + 1;
            for (size_t i = 0; i < limit && out.size() < max_results; ++i) {
                if (patchp::aob_match_at(buf.data(), i, pattern, mask)) {
                    ScanResult sr;
                    sr.addr = cur + i;
                    sr.rva = (base && sr.addr >= base) ? (sr.addr - base) : 0;
                    sr.value.assign(buf.begin() + static_cast<ptrdiff_t>(i),
                                    buf.begin() + static_cast<ptrdiff_t>(i + pattern.size()));
                    out.push_back(std::move(sr));
                }
            }
        }
    }
    return true;
}

static size_t vtype_size(const std::string& vt) {
    if (vt == "u8" || vt == "i8") return 1;
    if (vt == "u16" || vt == "i16") return 2;
    if (vt == "u32" || vt == "i32" || vt == "f32") return 4;
    if (vt == "u64" || vt == "i64" || vt == "f64") return 8;
    return 4;
}


static int vt_id(const std::string& vt) {
    static const char* names[] = {"u8","i8","u16","i16","u32","i32","f32","u64","i64","f64"};
    for (int i = 0; i < 10; ++i) if (vt == names[i]) return i;
    return -1;
}

// Switch-based decode: the initial scan calls this for every element of the process (hundreds of
// millions on a game with GBs of data), so no string compares inside the loop.
static inline double decode_vt(const uint8_t* p, int id) {
    switch (id) {
    case 0: return *p;
    case 1: return *reinterpret_cast<const int8_t*>(p);
    case 2: { uint16_t v; memcpy(&v, p, 2); return v; }
    case 3: { int16_t v;  memcpy(&v, p, 2); return v; }
    case 4: { uint32_t v; memcpy(&v, p, 4); return static_cast<double>(v); }
    case 5: { int32_t v;  memcpy(&v, p, 4); return static_cast<double>(v); }
    case 6: { float v;    memcpy(&v, p, 4); return static_cast<double>(v); }
    case 7: { uint64_t v; memcpy(&v, p, 8); return static_cast<double>(v); }
    case 8: { int64_t v;  memcpy(&v, p, 8); return static_cast<double>(v); }
    case 9: { double v;   memcpy(&v, p, 8); return v; }
    default: return 0.0;
    }
}

// A scan holds scan_mu_ for its whole duration. A second scan does not wait for it (it would pin an HTTP worker
// thread): it is refused at once. Status reads use pub_stats_ and never touch scan_mu_.
bool MemEngine::scan_value(pid_t pid, const std::string& mode, const std::string& vtype,
                           const std::string& val_a, const std::string& val_b,
                           size_t max_results, std::vector<ScanResult>& out, std::string& err,
                           bool include_device, uint64_t snapshot_cap_bytes, uint64_t time_limit_s) {
    out.clear();
    if (pthread_mutex_trylock(&scan_mu_) != 0) {
        err = "busy: another scan is still running; POST /scan/reset stops it";
        return false;
    }
    scan_cancel_.store(false);
    constexpr uint64_t kDefaultLimitS = 60, kMaxLimitS = 600;
    const uint64_t limit_s = time_limit_s ? std::min(time_limit_s, kMaxLimitS) : kDefaultLimitS;
    scansnap::Control ctl;
    ctl.cancel = &scan_cancel_;
    ctl.now_ms = [] { return monotonic_ms(); };
    ctl.start();
    ctl.deadline_ms = ctl.started_ms + limit_s * 1000;
    ctl.progress = [&](const char* phase, uint64_t done, uint64_t total, uint64_t elapsed_ms) {
        LogHub::instance().push("scan", "INFO", std::string(phase) + ": " + std::to_string(done >> 20) + " of " +
                                std::to_string(total >> 20) + " MB after " + std::to_string(elapsed_ms / 1000) + " s");
    };
    scan_ctl_ = &ctl;
    const uint64_t t0 = ctl.started_ms;
    bool ok = scan_value_locked(pid, mode, vtype, val_a, val_b, max_results, out, err, include_device, snapshot_cap_bytes);
    scan_ctl_ = nullptr;
    scan_publish();
    LogHub::instance().push("scan", ok ? "INFO" : "WARN",
                            std::string("scan ") + mode + (ok ? " done" : (" failed: " + err)) + " in " +
                            std::to_string((monotonic_ms() - t0)) + " ms" +
                            (scan_stats_.stop_reason.empty() ? std::string() : (" (stopped: " + scan_stats_.stop_reason + ")")));
    pthread_mutex_unlock(&scan_mu_);
    return ok;
}

bool MemEngine::scan_value_locked(pid_t pid, const std::string& mode, const std::string& vtype,
                                  const std::string& val_a, const std::string& val_b,
                                  size_t max_results, std::vector<ScanResult>& out, std::string& err,
                                  bool include_device, uint64_t snapshot_cap_bytes) {
    const bool has_previous = scan_pid_ == pid && scan_vtype_ == vtype;
    if (!scansnap::scan_args_ok(mode, vtype, val_a, val_b, has_previous, err)) return false;
    DeviceReadsScope dev_scope(true);  // regions are filtered by is_scannable_vma below
    size_t sz = vtype_size(vtype);
    const int vid = vt_id(vtype);
    double target_a = strtod(val_a.c_str(), nullptr);
    double target_b = strtod(val_b.c_str(), nullptr);
    uint64_t base = get_image_base(pid);

    // The caller's max_results only limits what is returned; exact/range scans keep up to kCacheCap candidates
    // in a list (reported as truncated when the cap is hit). "unknown" scans use a disk-backed snapshot
    // (scan_snapshot.hpp) that covers all scannable memory up to a disk cap.
    constexpr size_t kCacheCap = 500000;
    constexpr uint64_t kDefaultSnapCap = 64ULL << 20;   // 64 MB: what was verified on a console (v1.1.2)
    constexpr uint64_t kHardSnapCap = 2048ULL << 20;
    constexpr uint64_t kDiskReserve = 256ULL << 20;
    const size_t want_back = std::min<size_t>(std::max<size_t>(max_results, 64), 4096);
    max_results = kCacheCap;

    auto to_results = [&](const std::vector<scansnap::Hit>& hits) {
        std::vector<ScanResult> r;
        r.reserve(hits.size());
        for (const auto& h : hits) {
            ScanResult sr;
            sr.addr = h.addr;
            sr.rva = (base && h.addr >= base) ? (h.addr - base) : 0;
            sr.value = h.value;
            r.push_back(std::move(sr));
        }
        return r;
    };

    const bool snap_active = snap_ && snap_->open() && scan_pid_ == pid && scan_vtype_ == vtype;
    bool is_refinement = (mode == "changed" || mode == "unchanged" || mode == "increased" ||
                          mode == "decreased" || mode == "diff" ||
                          ((!scan_cache_.empty() || snap_active) && scan_pid_ == pid && scan_vtype_ == vtype &&
                           mode != "new_exact" && mode != "unknown"));

    // Remembered addresses are only read while they are still inside a scannable mapping (see RangeSet).
    scansnap::RangeSet still_scannable;
    if (is_refinement && (snap_active || (!scan_cache_.empty() && scan_pid_ == pid))) {
        for (const auto& v : get_vm_map(pid)) {
            if (is_scannable_vma(v, true, include_device) && (v.prot & KVME_PROT_WRITE) && v.end > v.start) still_scannable.add(v.start, v.end - v.start);
        }
    }

    if (is_refinement && snap_active) {
        scansnap::ReadMem rd = [&](uint64_t addr, void* buf, size_t len) {
            if (!still_scannable.contains(addr, len)) return false;
            std::string rerr;
            return read_mem(pid, addr, static_cast<uint8_t*>(buf), len, rerr);
        };
        if (!snap_->refine(mode, target_a, target_b, rd, err)) {
            // A refinement that was stopped half way would leave the snapshot half refined: drop it.
            if (err.compare(0, 14, "scan stopped: ") == 0) {
                scan_stats_.stop_reason = err.substr(14);
                snap_.reset();
                scan_cache_.clear();
                scan_pid_ = -1;
                err += " (the scan was dropped; start a new one)";
            }
            return false;
        }
        scan_stats_.candidates = snap_->alive();
        std::vector<scansnap::Hit> hits;
        if (snap_->alive() <= kCacheCap) {
            // Few enough survivors: continue with the cheap in-memory list and give the disk back.
            if (!snap_->collect(kCacheCap, hits)) { err = "snapshot read failed"; return false; }
            scan_cache_ = to_results(hits);
            snap_.reset();
            scan_stats_.engine = "list";
        } else if (!snap_->collect(want_back, hits)) {
            err = "snapshot read failed";
            return false;
        }
        if (scan_stats_.engine == "list") {
            out.assign(scan_cache_.begin(), scan_cache_.begin() + static_cast<ptrdiff_t>(std::min(scan_cache_.size(), want_back)));
        } else {
            out = to_results(hits);
        }
        return true;
    }

    if (is_refinement && !scan_cache_.empty() && scan_pid_ == pid) {
        std::vector<ScanResult> next_cache;
        next_cache.reserve(std::min(scan_cache_.size(), max_results));
        std::vector<uint8_t> cur_bytes(sz);
        size_t polled = 0;
        for (const auto& prev : scan_cache_) {
            std::string rerr;
            if (scan_ctl_ && (++polled & 0xFFF) == 0) {
                if (const char* why = scan_ctl_->poll("refine", polled, scan_cache_.size())) {
                    scan_stats_.stop_reason = why;
                    scan_cache_.clear();
                    scan_pid_ = -1;
                    err = std::string("scan stopped: ") + why + " (the scan was dropped; start a new one)";
                    return false;
                }
            }
            if (!still_scannable.contains(prev.addr, sz)) continue;
            if (!read_mem(pid, prev.addr, cur_bytes.data(), sz, rerr)) continue;
            double old_v = decode_vt(prev.value.data(), vid);
            double new_v = decode_vt(cur_bytes.data(), vid);
            bool keep = false;
            if (mode == "changed" || mode == "diff") keep = (cur_bytes != prev.value);
            else if (mode == "unchanged") keep = (cur_bytes == prev.value);
            else if (mode == "increased") keep = (new_v > old_v);
            else if (mode == "decreased") keep = (new_v < old_v);
            else if (mode == "range")     keep = (new_v >= target_a && new_v <= target_b);
            else /* exact */              keep = (new_v == target_a);
            if (keep) {
                ScanResult sr = prev;
                sr.value = cur_bytes;
                next_cache.push_back(std::move(sr));
                if (next_cache.size() >= max_results) break;
            }
        }
        scan_cache_ = std::move(next_cache);
        scan_stats_.candidates = scan_cache_.size();   // `truncated` stays sticky from the first scan
        out.assign(scan_cache_.begin(), scan_cache_.begin() + static_cast<ptrdiff_t>(std::min(scan_cache_.size(), want_back)));
        return true;
    }

    if (mode == "changed" || mode == "unchanged" || mode == "increased" || mode == "decreased" || mode == "diff") {
        scan_stats_.candidates = 0;      // the scan before left nothing: still nothing
        return true;
    }

    // Initial scan over the RW VMAs (skipping slow/GPU/device VMAs)
    scan_pid_ = pid;
    scan_vtype_ = vtype;
    scan_cache_.clear();
    snap_.reset();
    scan_stats_ = ScanStats();
    auto vmas = get_vm_map(pid);

    if (mode == "unknown") {
        std::vector<scansnap::Region> regions;
        for (const auto& v : vmas) {
            if (!is_scannable_vma(v, true, include_device)) continue;
            if (!(v.prot & KVME_PROT_WRITE)) continue;   // value scans target RW data/heap
            if (v.end > v.start) regions.push_back({v.start, v.end - v.start});
        }
        mkdir("/data/ps5_mod_env", 0755);
        mkdir("/data/ps5_mod_env/scan", 0755);
        struct statvfs sv{};
        uint64_t free_bytes = 0;
        if (statvfs("/data/ps5_mod_env/scan", &sv) == 0) {
            free_bytes = static_cast<uint64_t>(sv.f_bavail) * static_cast<uint64_t>(sv.f_frsize);
        }
        const uint64_t requested = snapshot_cap_bytes ? snapshot_cap_bytes : kDefaultSnapCap;
        const uint64_t cap = scansnap::clamp_cap(requested, free_bytes, kDiskReserve, kHardSnapCap);
        if (cap == 0) {
            scan_pid_ = -1;
            err = "Not enough free disk space for a scan snapshot (" + std::to_string(free_bytes >> 20) +
                  " MB free, 256 MB are kept in reserve). Free some space or use exact/range scans.";
            return false;
        }
        snap_.reset(new scansnap::Snapshot("/data/ps5_mod_env/scan/snapshot.bin", cap, vid));
        scansnap::ReadMem rd = [&](uint64_t addr, void* buf, size_t len) {
            std::string rerr;
            return read_mem(pid, addr, static_cast<uint8_t*>(buf), len, rerr);
        };
        if (!snap_->build(regions, rd, err, scan_ctl_)) {
            snap_.reset();
            scan_pid_ = -1;
            return false;
        }
        const scansnap::Stats& st = snap_->stats();
        scan_stats_.truncated = st.truncated;
        scan_stats_.stop_reason = st.stop_reason;
        scan_stats_.scanned_bytes = st.scanned_bytes;
        scan_stats_.scannable_bytes = st.scannable_bytes;
        scan_stats_.cap_bytes = st.cap_bytes;
        scan_stats_.candidates = snap_->alive();
        scan_stats_.engine = "snapshot";
        std::vector<scansnap::Hit> hits;
        snap_->collect(want_back, hits);
        out = to_results(hits);
        return true;
    }

    const size_t kChunk = 256 * 1024;
    std::vector<uint8_t> buf(kChunk);
    uint64_t scannable = 0, scanned = 0;
    bool truncated = false;
    for (const auto& v : vmas) {
        if (!is_scannable_vma(v, true, include_device)) continue;
        if (!(v.prot & KVME_PROT_WRITE)) continue; // value scans target RW data/heap
        scannable += v.end - v.start;
        if (truncated) continue;                   // keep counting the size, stop reading
        for (uint64_t cur = v.start; cur < v.end; cur += kChunk) {
            if (scan_cache_.size() >= max_results) { truncated = true; break; }
            if (scan_ctl_) {
                if (const char* why = scan_ctl_->poll("scan", scanned, scannable)) {
                    scan_stats_.stop_reason = why;
                    truncated = true;
                    break;
                }
            }
            size_t to_read = static_cast<size_t>(std::min<uint64_t>(kChunk, v.end - cur));
            std::string rerr;
            if (!read_mem(pid, cur, buf.data(), to_read, rerr)) continue;
            scanned += to_read;
            for (size_t i = 0; i + sz <= to_read; i += sz) {
                if (scan_cache_.size() >= max_results) { truncated = true; break; }
                double val = decode_vt(buf.data() + i, vid);
                bool keep = false;
                if (mode == "range") keep = (val >= target_a && val <= target_b);
                else keep = (val == target_a);
                if (keep) {
                    ScanResult sr;
                    sr.addr = cur + i;
                    sr.rva = (base && sr.addr >= base) ? (sr.addr - base) : 0;
                    sr.value.assign(buf.begin() + static_cast<ptrdiff_t>(i),
                                    buf.begin() + static_cast<ptrdiff_t>(i + sz));
                    scan_cache_.push_back(std::move(sr));
                }
            }
            if (truncated) break;
        }
    }
    scan_stats_.truncated = truncated;
    if (truncated && scan_stats_.stop_reason.empty()) scan_stats_.stop_reason = "cap";
    scan_stats_.scanned_bytes = scanned;
    scan_stats_.scannable_bytes = scannable;
    scan_stats_.candidates = scan_cache_.size();
    scan_stats_.engine = "list";
    out.assign(scan_cache_.begin(), scan_cache_.begin() + static_cast<ptrdiff_t>(std::min(scan_cache_.size(), want_back)));
    return true;
}

void MemEngine::scan_reset() {
    scan_cancel_.store(true);          // a running scan stops at its next chunk and releases scan_mu_
    MutexGuard g(&scan_mu_);
    scan_cancel_.store(false);
    scan_pid_ = -1;
    scan_cache_.clear();
    snap_.reset();   // deletes the snapshot file
    scan_stats_ = ScanStats();
    scan_publish();
}

void MemEngine::scan_publish() {
    MutexGuard g(&stat_mu_);
    pub_stats_ = scan_stats_;
    pub_cached_ = snap_ ? static_cast<size_t>(snap_->alive()) : scan_cache_.size();
}

size_t MemEngine::scan_cached_count() const {
    MutexGuard g(&stat_mu_);
    return pub_cached_;
}

ScanStats MemEngine::scan_last_stats() const {
    MutexGuard g(&stat_mu_);
    return pub_stats_;
}

void MemEngine::scan_cleanup_dir() {
    MutexGuard g(&scan_mu_);
    snap_.reset();
    DIR* d = opendir("/data/ps5_mod_env/scan");
    if (!d) return;
    while (struct dirent* e = readdir(d)) {
        if (scansnap::is_snapshot_file_name(e->d_name)) {
            std::string p = std::string("/data/ps5_mod_env/scan/") + e->d_name;
            unlink(p.c_str());
        }
    }
    closedir(d);
}

bool MemEngine::clear_all_watchpoints(pid_t pid) {
    if (!is_process_alive(pid)) return false;
    int num_lwps = ps5_ptrace(PT_GETNUMLWPS, pid, nullptr, 0);
    if (num_lwps <= 0) return false;
    std::vector<lwpid_t> lwps(static_cast<size_t>(num_lwps));
    if (ps5_ptrace(PT_GETLWPLIST, pid, reinterpret_cast<caddr_t>(lwps.data()), num_lwps) < 0) {
        return false;
    }
    struct dbreg dbr{};
    memset(&dbr, 0, sizeof(dbr));
    for (lwpid_t tid : lwps) {
        ps5_ptrace(PT_SETDBREGS, tid, reinterpret_cast<caddr_t>(&dbr), 0);
    }
    return true;
}

bool MemEngine::set_watchpoint(pid_t pid, uint64_t addr, int size_bytes, const std::string& access_type,
                               uint32_t timeout_ms, std::vector<WatchpointHit>& hits,
                               std::string& err_code, std::string& err_hint) {
    hits.clear();
    ProcInfo pi;
    if (!get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }

    uint64_t rw_bits = 0, len_bits = 0;
    if (!hookpolicy::watch_bits(access_type, size_bytes, addr, rw_bits, len_bits, err_hint)) {
        err_code = "E_INVALID_ARG";
        return false;
    }
    if (!range_mapped(pid, addr, access_type == "exec" ? 1 : static_cast<size_t>(size_bytes))) {
        err_code = "E_INVALID_ARG";
        err_hint = "Nothing is mapped at " + hex_u64(addr);
        return false;
    }
    timeout_ms = std::min<uint32_t>(timeout_ms, kMaxTraceMs);

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH";
        err_hint = ptrace_fail_text("PT_ATTACH");
        return false;
    }

    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }

    // Mandatory crash-safe RAII cleanup: ALWAYS clear DR0-DR7 & detach cleanly on exit/timeout/error
    struct DrCleanup {
        pid_t p;
        MemEngine* eng;
        bool running = false;
        ~DrCleanup() {
            if (running) stop_and_drain(p, [this] { eng->clear_all_watchpoints(p); });
            eng->clear_all_watchpoints(p);
            detach_resume(p);
        }
    } cleanup{pid, this};

    int num_lwps = ps5_ptrace(PT_GETNUMLWPS, pid, nullptr, 0);
    if (num_lwps <= 0) {
        err_code = "E_PTRACE_LWP";
        err_hint = "Failed to enumerate target threads";
        return false;
    }
    std::vector<lwpid_t> lwps(static_cast<size_t>(num_lwps));
    ps5_ptrace(PT_GETLWPLIST, pid, reinterpret_cast<caddr_t>(lwps.data()), num_lwps);

    struct dbreg dbr{};
    memset(&dbr, 0, sizeof(dbr));
    dbr.dr[0] = addr;
    dbr.dr[6] = 0;
    dbr.dr[7] = (1ULL << 0) | (rw_bits << 16) | (len_bits << 18); // L0=1, RW0, LEN0

    size_t armed = 0;
    for (lwpid_t tid : lwps) {
        if (ps5_ptrace(PT_SETDBREGS, tid, reinterpret_cast<caddr_t>(&dbr), 0) == 0) ++armed;
    }
    if (armed == 0) {      // "no hits" would be a wrong answer
        err_code = "E_PTRACE_DBREGS";
        err_hint = ptrace_fail_text("PT_SETDBREGS");
        return false;
    }

    ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), 0);
    cleanup.running = true;

    uint64_t deadline = monotonic_ms() + (timeout_ms ? timeout_ms : 5000);
    uint64_t base = get_image_base(pid);

    while (monotonic_ms() < deadline && hits.size() < 16) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (WIFSTOPPED(status)) {
                int sig = WSTOPSIG(status);
                if (sig == SIGTRAP) {
                    struct ptrace_lwpinfo lwp{};
                    ps5_ptrace(PT_LWPINFO, pid, reinterpret_cast<caddr_t>(&lwp), sizeof(lwp));
                    struct reg regs{};
                    if (ps5_ptrace(PT_GETREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&regs), 0) == 0) {
                        WatchpointHit h;
                        h.ts_ms = unix_ms();
                        h.pid = pid;
                        h.lwpid = lwp.pl_lwpid;
                        h.rip = static_cast<uint64_t>(regs.r_rip);
                        h.rva = hookpolicy::rva_in_image(h.rip, base);
                        h.watched_addr = addr;
                        h.slot = 0;
                        h.rax = static_cast<uint64_t>(regs.r_rax);
                        h.rbx = static_cast<uint64_t>(regs.r_rbx);
                        h.rcx = static_cast<uint64_t>(regs.r_rcx);
                        h.rdx = static_cast<uint64_t>(regs.r_rdx);
                        h.rsi = static_cast<uint64_t>(regs.r_rsi);
                        h.rdi = static_cast<uint64_t>(regs.r_rdi);
                        h.rbp = static_cast<uint64_t>(regs.r_rbp);
                        h.rsp = static_cast<uint64_t>(regs.r_rsp);
                        h.r8  = static_cast<uint64_t>(regs.r_r8);
                        h.r9  = static_cast<uint64_t>(regs.r_r9);
                        h.r10 = static_cast<uint64_t>(regs.r_r10);
                        h.r11 = static_cast<uint64_t>(regs.r_r11);
                        // Capture XMM0-XMM7 float/double registers (critical for game HP/XYZ/FOV/camera)
                        struct fpreg fpregs{};
                        if (ps5_ptrace(PT_GETFPREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&fpregs), 0) == 0) {
                            for (int xi = 0; xi < 8; ++xi) {
                                memcpy(&h.xmm_f32[xi], fpregs.fpr_xacc[xi], sizeof(float));
                                memcpy(&h.xmm_f64[xi], fpregs.fpr_xacc[xi], sizeof(double));
                            }
                        }
                        // Capture 16 instruction bytes at RIP for 0-roundtrip host disassembly
                        uint8_t insn_buf[16]{};
                        std::string ierr;
                        if (read_mem(pid, h.rip, insn_buf, sizeof(insn_buf), ierr)) {
                            h.insn_hex = hex_encode(insn_buf, sizeof(insn_buf));
                        }
                        hits.push_back(h);
                    }
                    // Clear DR6 status & resume with RF=1 to avoid re-trigger loop on same instruction
                    struct dbreg cur_dr{};
                    if (ps5_ptrace(PT_GETDBREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&cur_dr), 0) == 0) {
                        cur_dr.dr[6] = 0;
                        ps5_ptrace(PT_SETDBREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&cur_dr), 0);
                    }
                    ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), 0);
                } else {
                    // Pass through non-SIGTRAP signal
                    ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), sig);
                }
            } else {
                break;
            }
        } else {
            usleep(5000);
        }
    }

    return true;  // DrCleanup stops the target, clears DR0-DR7, drains traps and detaches
}

// Remote System V AMD64 ABI call via ptrace register hijack.
//
// The return trap is an INT3 that ALREADY exists in the target's inter-function
// padding, so no code is modified and no other thread can ever run into it.
// (Patching 0xCC at the interrupted RIP lands inside a shared libkernel syscall
// stub: another thread hits it first and the process dies with SIGTRAP.)
uint64_t MemEngine::find_trap_padding(pid_t pid) {
    uint64_t bases[2] = {get_image_base(pid), 0};
    uint32_t h = 0;
    if (kdynlib_handle(pid, "libkernel.sprx", &h) == 0 ||
        kdynlib_handle(pid, "libkernel_sys.sprx", &h) == 0) {
        intptr_t b = kdynlib_mapbase_addr(pid, h);
        if (b > 0) bases[1] = static_cast<uint64_t>(b);
    }
    std::vector<uint8_t> buf(64 * 1024);
    for (uint64_t base : bases) {
        std::string err;
        if (!base || !read_mem(pid, base, buf.data(), buf.size(), err)) continue;
        size_t run = 0;
        for (size_t i = 0; i < buf.size(); ++i) {
            run = (buf[i] == 0xCC) ? run + 1 : 0;
            // Middle of an 8-byte run: trap-2 is also INT3 (syscall restart rewinds RIP by 2)
            if (run == 8) return base + i - 3;
        }
    }
    return 0;
}

// Continues the stopped target until thread `tid` stops on SIGTRAP or faults.
// Returns the stop signal, or 0 on timeout (target is left stopped either way).
static int run_until_trap(pid_t pid, lwpid_t tid, uint32_t timeout_ms, uint64_t* fault_addr = nullptr) {
    int status = 0;
    ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), 0);
    uint64_t deadline = monotonic_ms() + timeout_ms;
    while (monotonic_ms() < deadline) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (!WIFSTOPPED(status)) return -1;  // target exited
            int sig = WSTOPSIG(status);
            struct ptrace_lwpinfo lwp{};
            ps5_ptrace(PT_LWPINFO, pid, reinterpret_cast<caddr_t>(&lwp), sizeof(lwp));
            if (lwp.pl_lwpid == tid &&
                (sig == SIGTRAP || sig == SIGSEGV || sig == SIGBUS || sig == SIGILL)) {
                if (fault_addr && (lwp.pl_flags & PL_FLAG_SI)) {
                    *fault_addr = reinterpret_cast<uint64_t>(lwp.pl_siginfo.si_addr);
                }
                return sig;
            }
            ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), sig == SIGSTOP ? 0 : sig);
        } else {
            usleep(1000);
        }
    }
    kill(pid, SIGSTOP);
    waitpid(pid, &status, 0);
    return 0;
}

bool MemEngine::remote_call(pid_t pid, uint64_t fn_addr, const uint64_t args[6],
                            uint64_t& ret_out, std::string& err_code, std::string& err_hint,
                            std::string* fault_json) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }
    // Jumping into a non-executable page takes the whole game down: refuse instead
    if (!executable_at(get_vm_map(pid), fn_addr)) {
        err_code = "E_NOT_EXECUTABLE";
        err_hint = "Target address " + hex_u64(fn_addr) + " is not in an executable mapping";
        return false;
    }
    uint64_t trap = find_trap_padding(pid);
    if (!trap) {
        err_code = "E_NO_TRAP";
        err_hint = "No INT3 padding found to use as a return trap";
        return false;
    }

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH";
        err_hint = ptrace_fail_text("PT_ATTACH");
        return false;
    }
    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }

    int num = ps5_ptrace(PT_GETNUMLWPS, pid, nullptr, 0);
    std::vector<lwpid_t> lwps(num > 0 ? static_cast<size_t>(num) : 0);
    if (num > 0) ps5_ptrace(PT_GETLWPLIST, pid, reinterpret_cast<caddr_t>(lwps.data()), num);

    bool ok = false;
    std::string why = "No thread reached the trap (all blocked in the kernel)";
    size_t tries = std::min<size_t>(lwps.size(), 24);
    for (size_t t = 0; t < tries; ++t) {
        lwpid_t tid = lwps[t];
        struct reg orig{};
        struct fpreg orig_fp{};
        if (ps5_ptrace(PT_GETREGS, tid, reinterpret_cast<caddr_t>(&orig), 0) != 0) continue;
        bool have_fp = ps5_ptrace(PT_GETFPREGS, tid, reinterpret_cast<caddr_t>(&orig_fp), 0) == 0;

        // Stage 1: park the thread on the trap so any syscall it was inside completes
        // first; otherwise the syscall return path overwrites the call's registers.
        struct reg park = orig;
        park.r_rip = static_cast<int64_t>(trap);
        if (ps5_ptrace(PT_SETREGS, tid, reinterpret_cast<caddr_t>(&park), 0) != 0) continue;
        int sig = run_until_trap(pid, tid, 250);
        if (sig == -1) break;
        if (sig != SIGTRAP) {
            ps5_ptrace(PT_SETREGS, tid, reinterpret_cast<caddr_t>(&orig), 0);
            continue;
        }
        struct reg clean{};
        ps5_ptrace(PT_GETREGS, tid, reinterpret_cast<caddr_t>(&clean), 0);
        // trap+1: syscall finished (or thread was in userland). trap-1: it wants a restart.
        bool restart = static_cast<uint64_t>(clean.r_rip) == trap - 1;
        clean.r_rip = restart ? orig.r_rip - 2 : orig.r_rip;

        // Stage 2: the actual call, returning into the trap
        uint64_t rsp = ((static_cast<uint64_t>(orig.r_rsp) - 512ULL) & ~0xFULL) - 8;
        std::string werr;
        struct reg call = clean;
        call.r_rip = static_cast<int64_t>(fn_addr);
        call.r_rsp = static_cast<int64_t>(rsp);
        call.r_rdi = static_cast<int64_t>(args[0]);
        call.r_rsi = static_cast<int64_t>(args[1]);
        call.r_rdx = static_cast<int64_t>(args[2]);
        call.r_rcx = static_cast<int64_t>(args[3]);
        call.r_r8  = static_cast<int64_t>(args[4]);
        call.r_r9  = static_cast<int64_t>(args[5]);
        call.r_rax = 0;

        if (write_mem_raw(pid, rsp, &trap, sizeof(trap), werr) &&
            ps5_ptrace(PT_SETREGS, tid, reinterpret_cast<caddr_t>(&call), 0) == 0) {
            uint64_t fault_addr = 0;
            sig = run_until_trap(pid, tid, 5000, &fault_addr);
            struct reg end{};
            ps5_ptrace(PT_GETREGS, tid, reinterpret_cast<caddr_t>(&end), 0);
            if (sig == SIGTRAP && static_cast<uint64_t>(end.r_rip) == trap + 1) {
                ret_out = static_cast<uint64_t>(end.r_rax);
                ok = true;
            } else {
                why = sig == 0 ? "Remote function did not return within 5s"
                               : "Remote function faulted (signal " + std::to_string(sig) + ")";
                if (fault_json) {  // read before the thread gets its own registers back
                    const uint64_t rip = static_cast<uint64_t>(end.r_rip);
                    uint64_t isz = 0;
                    const uint64_t ibase = get_image_base(pid, &isz);
                    uint8_t insn[16]{};
                    std::string ierr;
                    const bool have_insn = read_mem(pid, rip, insn, sizeof(insn), ierr);
                    auto reg = [](const char* n, uint64_t v) { return std::string(",\"") + n + "\":" + json_str(hex_u64(v)); };
                    *fault_json = "{\"signal\":" + std::to_string(sig > 0 ? sig : 0) +
                        ",\"timed_out\":" + (sig == 0 ? "true" : "false") +
                        reg("fault_rip", rip) +
                        reg("fault_rva", (ibase && rip >= ibase && rip < ibase + isz) ? rip - ibase : 0) +
                        reg("fault_addr", fault_addr) +
                        reg("rax", end.r_rax) + reg("rbx", end.r_rbx) + reg("rcx", end.r_rcx) + reg("rdx", end.r_rdx) +
                        reg("rsi", end.r_rsi) + reg("rdi", end.r_rdi) + reg("rsp", end.r_rsp) + reg("rbp", end.r_rbp) +
                        reg("r8", end.r_r8) + reg("r9", end.r_r9) +
                        ",\"insn_hex\":" + json_str(have_insn ? hex_encode(insn, sizeof(insn)) : "") + "}";
                }
            }
        } else {
            why = "Failed to prepare the call frame: " + werr;
        }
        ps5_ptrace(PT_SETREGS, tid, reinterpret_cast<caddr_t>(&clean), 0);
        if (have_fp) ps5_ptrace(PT_SETFPREGS, tid, reinterpret_cast<caddr_t>(&orig_fp), 0);
        break;
    }
    detach_resume(pid);

    {
        MutexGuard cg(&call_mu_);
        CallLogEntry ce;
        ce.ts_ms = unix_ms();
        ce.pid = pid;
        ce.fn_addr = fn_addr;
        memcpy(ce.args, args, sizeof(ce.args));
        ce.ret = ret_out;
        ce.ok = ok;
        if (call_log_.size() >= 256) call_log_.erase(call_log_.begin());
        call_log_.push_back(ce);
    }

    if (!ok) {
        err_code = "E_REMOTE_CALL";
        err_hint = why;
    }
    return ok;
}

bool MemEngine::alloc_private_trampoline(pid_t pid, size_t size_bytes, uint64_t& addr_out,
                                         std::string& err_code, std::string& err_hint) {
    return alloc_trampoline_near(pid, size_bytes, 0, addr_out, err_code, err_hint);
}

bool MemEngine::free_private_region(pid_t pid, uint64_t addr, size_t size_bytes, std::string& err) {
    if (addr < 0x10000 || (addr & 0x3FFF) != 0 || size_bytes == 0) {
        err = "refusing to unmap an address that was not returned by alloc_private_trampoline";
        return false;
    }
    size_bytes = (size_bytes + 16383) & ~static_cast<size_t>(16383);
    uint32_t lk_handle = 0;
    if (kdynlib_handle(pid, "libkernel.sprx", &lk_handle) != 0 &&
        kdynlib_handle(pid, "libkernel_sys.sprx", &lk_handle) != 0) {
        err = "libkernel handle not found";
        return false;
    }
    intptr_t munmap_addr = kdynlib_dlsym(pid, lk_handle, "munmap");
    if (munmap_addr <= 0) {
        err = "munmap not found in target libkernel";
        return false;
    }
    uint64_t args[6] = {addr, static_cast<uint64_t>(size_bytes), 0, 0, 0, 0};
    uint64_t ret = 0;
    std::string c, h;
    if (!remote_call(pid, static_cast<uint64_t>(munmap_addr), args, ret, c, h)) {
        err = c + ": " + h;
        return false;
    }
    if (static_cast<int32_t>(ret) != 0) {
        err = "munmap returned " + std::to_string(static_cast<int32_t>(ret));
        return false;
    }
    return true;
}

bool MemEngine::alloc_trampoline_near(pid_t pid, size_t size_bytes, uint64_t near_addr, uint64_t& addr_out,
                                      std::string& err_code, std::string& err_hint) {
    // Hardware Rule #3: ALWAYS allocate a private 16 KB RX mmap trampoline page — NEVER carve shared eboot.bin caves
    size_t page_sz = 16384;
    if (size_bytes < page_sz) size_bytes = page_sz;
    size_bytes = (size_bytes + page_sz - 1) & ~(page_sz - 1);
    if (size_bytes > 65536) {
        // Hardware Rule #2: keep in-game anonymous allocations tiny
        err_code = "E_ALLOC_TOO_LARGE";
        err_hint = "Private trampoline allocation capped at 64 KB to protect PS5 flexible RAM";
        return false;
    }

    uint32_t lk_handle = 0;
    if (kdynlib_handle(pid, "libkernel.sprx", &lk_handle) != 0 &&
        kdynlib_handle(pid, "libkernel_sys.sprx", &lk_handle) != 0) {
        err_code = "E_DYNLIB";
        err_hint = "Could not locate libkernel handle in target process";
        return false;
    }
    intptr_t mmap_addr = kdynlib_dlsym(pid, lk_handle, "mmap");
    if (mmap_addr <= 0) {
        err_code = "E_DYNLIB_SYM";
        err_hint = "Could not resolve mmap in target libkernel";
        return false;
    }

    uint64_t ret = 0;
    {
        // near_addr == 0: let the kernel choose. Otherwise offer hints around near_addr and keep the first
        // page that lands within the rel32 reach (+-1.75 GB); a page that lands elsewhere is unmapped again.
        static const int64_t kHints[] = {0x20000000, 0x30000000, 0x40000000, 0x60000000, -0x20000000, -0x10000000,
                                         0x10000000, 0x50000000};
        intptr_t munmap_addr = near_addr ? kdynlib_dlsym(pid, lk_handle, "munmap") : 0;
        const int tries = near_addr ? static_cast<int>(sizeof(kHints) / sizeof(kHints[0])) : 1;
        bool placed = false;
        for (int t = 0; t < tries && !placed; ++t) {
            uint64_t hint = 0;
            if (near_addr) {
                int64_t hv = static_cast<int64_t>(near_addr) + kHints[t];
                if (hv < 0x10000) continue;
                hint = static_cast<uint64_t>(hv) & ~0x3FFFULL;
            }
            uint64_t args[6] = {
                hint,                                   // addr hint (0 = kernel's choice)
                static_cast<uint64_t>(size_bytes),      // len = 16 KB aligned
                PROT_READ | PROT_WRITE | PROT_EXEC,     // prot
                MAP_PRIVATE | MAP_ANON,                 // flags
                static_cast<uint64_t>(-1),              // fd = -1
                0                                       // offset = 0
            };
            ret = 0;
            if (!remote_call(pid, static_cast<uint64_t>(mmap_addr), args, ret, err_code, err_hint)) return false;
            if (ret < 0x10000 || (ret & 0xFFF) != 0) continue;
            if (!near_addr) { placed = true; break; }
            int64_t dist = static_cast<int64_t>(ret) - static_cast<int64_t>(near_addr);
            if (dist > -0x70000000LL && dist < 0x70000000LL) { placed = true; break; }
            if (munmap_addr > 0) {
                uint64_t uargs[6] = {ret, static_cast<uint64_t>(size_bytes), 0, 0, 0, 0};
                uint64_t ur = 0;
                std::string e1, e2;
                remote_call(pid, static_cast<uint64_t>(munmap_addr), uargs, ur, e1, e2);
            }
            ret = 0;
        }
        if (!placed && near_addr) {
            err_code = "E_NO_NEAR_CAVE";
            err_hint = "Could not place a code page within 2 GB of " + hex_u64(near_addr);
            return false;
        }
    }
    if (ret < 0x10000 || (ret & 0xFFF) != 0) {
        err_code = "E_MMAP_FAILED";
        err_hint = "Remote mmap returned MAP_FAILED";
        return false;
    }
    // The PS5 kernel silently drops PROT_EXEC from mmap(): grant it through the kernel
    // The kernel map walk can fail while the game is changing its own mappings: retry and
    // trust only what the VM map reports afterwards.
    bool exec_ok = false;
    for (int attempt = 0; attempt < 20 && !exec_ok; ++attempt) {
        if (attempt) usleep(5000);
        KMemLock kmem_lock;
        kernel_mprotect(pid, static_cast<intptr_t>(ret), size_bytes, PROT_READ | PROT_WRITE | PROT_EXEC);
        for (const auto& v : get_vm_map(pid)) {
            if (ret >= v.start && ret < v.end) {
                exec_ok = (v.prot & KVME_PROT_EXEC) != 0;
                break;
            }
        }
    }
    if (!exec_ok) {
        err_code = "E_MPROTECT";
        err_hint = "Could not make the private page executable";
        return false;
    }
    addr_out = ret;
    LogHub::instance().push("daemon", "INFO", "Allocated private " + std::to_string(size_bytes) +
                            "B RX trampoline at " + hex_u64(addr_out) + " in PID " + std::to_string(pid));
    return true;
}

std::vector<CallLogEntry> MemEngine::get_call_log(size_t limit) const {
    MutexGuard g(&call_mu_);
    if (limit == 0 || call_log_.size() <= limit) return call_log_;
    return std::vector<CallLogEntry>(call_log_.end() - static_cast<ptrdiff_t>(limit), call_log_.end());
}

bool MemEngine::install_hook(pid_t pid, const std::string& name, uint64_t target_addr, bool is_rva,
                             const std::string& mode, uint64_t detour_or_val, double float_val,
                             HookEntry& out, std::string& err_code, std::string& err_hint, bool allow_unknown_prologue) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) {
        err_code = "E_PROC_NOT_FOUND";
        err_hint = "PID not found";
        return false;
    }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) {
        return false;
    }

    uint64_t base = get_image_base(pid);
    uint64_t va = is_rva ? (base ? base + target_addr : 0) : target_addr;
    const bool detour = mode == "detour";
    const auto vmas = get_vm_map(pid);
    err_code = "E_INVALID_ARG";
    if (!hookpolicy::mode_ok(mode)) { err_hint = "mode is detour, ret_int or ret_float"; return false; }
    if (detour && detour_or_val == 0) { err_hint = "detour address required for mode=detour"; return false; }
    if (!executable_at(vmas, va)) { err_hint = "No code at " + hex_u64(va) + ": a hook goes to the start of a function"; return false; }
    if (detour && !executable_at(vmas, detour_or_val)) { err_hint = "The detour address " + hex_u64(detour_or_val) + " is not in executable memory"; return false; }
    err_code.clear();
    std::vector<uint8_t> patch;
    bool patch_xo = false;
    uint64_t tramp = 0;

    if (mode == "ret_int") {
        // 48 B8 <imm64> C3  (mov rax, imm64; ret) = 11 bytes
        patch.resize(11);
        patch[0] = 0x48; patch[1] = 0xB8;
        memcpy(patch.data() + 2, &detour_or_val, 8);
        patch[10] = 0xC3;
    } else if (mode == "ret_float") {
        // B8 <f32_bits> 66 0F 6E C0 C3  (mov eax, imm32; movd xmm0, eax; ret) = 10 bytes
        float fv = static_cast<float>(float_val);
        uint32_t bits = 0;
        memcpy(&bits, &fv, 4);
        patch.resize(10);
        patch[0] = 0xB8;
        memcpy(patch.data() + 1, &bits, 4);
        patch[5] = 0x66; patch[6] = 0x0F; patch[7] = 0x6E; patch[8] = 0xC0; patch[9] = 0xC3;
    } else {
        // Full 14-byte detour + private 16KB RX trampoline (stolen_bytes + abs_jmp back)
        // Execute-only target (VMA without the read bit): the jump must not read its operand from the code.
        for (const auto& v : vmas) {
            if (va >= v.start && va + 14 <= v.end) { patch_xo = (v.prot & 1) == 0 && (v.prot & 4) != 0; break; }
        }
        if (patch_xo) {
            patch.resize(13);
            hookenc::xo_jmp13(patch.data(), detour_or_val);
            LogHub::instance().push("daemon", "INFO", "Hook at " + hex_u64(va) +
                                    ": execute-only code, using mov r11,imm64 / jmp r11 (clobbers r11)");
        } else {
            patch.resize(14);
            hookenc::abs_jmp14(patch.data(), detour_or_val);
        }
    }

    {
        MutexGuard g(&hook_mu_);
        if (const uint64_t other = hookpolicy::overlapping(hooks_, pid, va, patch.size())) {
            err_code = "E_HOOK_EXISTS";
            err_hint = "Hook #" + std::to_string(other) + " is already at these bytes: remove it first";
            return false;
        }
    }

    std::vector<uint8_t> orig(patch.size());
    std::string rerr;
    if (!read_mem(pid, va, orig.data(), orig.size(), rerr)) {
        err_code = "E_MEM_READ";
        err_hint = rerr;
        return false;
    }

    if (detour) {
        // The trampoline runs the displaced instructions and jumps back. The displaced length must end on an instruction
        // boundary (14 bytes often cut one in half: the jump back would then land inside it and crash the game), and
        // none of those instructions may depend on its own address. When the decoder does not know the code the hook
        // is refused, unless the caller passes allow_unknown_prologue (old behaviour: exactly the 14 bytes, with a warning).
        size_t stolen = patch.size();
        uint8_t window[48];
        std::string verr;
        const bool window_ok = read_mem(pid, va, window, sizeof(window), verr);
        size_t n = 0;
        x86p::Kind k = window_ok ? x86p::stolen_length(window, sizeof(window), patch.size(), n) : x86p::Kind::Unknown;
        switch (hookpolicy::decide(window_ok, k, allow_unknown_prologue)) {
        case hookpolicy::Decision::RefuseUnsafe:
            err_code = "E_HOOK_UNSAFE_PROLOGUE";
            err_hint = "The first 14 bytes at " + hex_u64(va) + " contain a RIP-relative instruction or a relative jump/call; "
                       "a trampoline cannot copy it unchanged. Hook a different address, or use mode=ret_int/ret_float.";
            return false;
        case hookpolicy::Decision::RefuseUnknown:
            err_code = "E_HOOK_UNKNOWN_PROLOGUE";
            err_hint = std::string(window_ok ? "The code at " : "The bytes at ") + hex_u64(va) +
                       (window_ok ? " use an instruction the decoder does not know, so the end of the displaced bytes cannot be checked. "
                                  : " could not be read for the check. ") +
                       "Hook another address, or send allow_unknown_prologue=true to accept the risk (the game can crash).";
            return false;
        case hookpolicy::Decision::Use:
            if (window_ok && k == x86p::Kind::Ok) {
                stolen = n;
            } else {
                LogHub::instance().push("daemon", "WARN", "Hook at " + hex_u64(va) +
                    ": prologue not recognised, assuming the 14 displaced bytes end on an instruction boundary (allow_unknown_prologue)");
            }
            break;
        }
        // Only now: a refused hook must not cost the game a page each time
        if (!alloc_private_trampoline(pid, 16384, tramp, err_code, err_hint)) return false;
        std::vector<uint8_t> tramp_code(stolen + 14);
        if (stolen <= orig.size()) {
            memcpy(tramp_code.data(), orig.data(), stolen);
        } else {
            memcpy(tramp_code.data(), window, stolen);
        }
        hookenc::abs_jmp14(tramp_code.data() + stolen, va + stolen);
        std::string werr;
        if (!write_mem_raw(pid, tramp, tramp_code.data(), tramp_code.size(), werr)) {
            std::string ferr;
            free_private_region(pid, tramp, 16384, ferr);
            err_code = "E_MEM_WRITE";
            err_hint = werr;
            return false;
        }
    }

    {   // same checks and first-write backup as write_mem, but with the game's threads stopped
        std::string bpath;
        SafetyGuard::instance().ensure_first_write_backup(pi.title_id, bpath);
        std::string qerr;
        if (!write_code_quiesced(pid, va, patch.data(), patch.size(), qerr)) {
            err_code = "E_MEM_WRITE";
            err_hint = qerr;
            return false;
        }
    }

    HookEntry he;
    {
        MutexGuard g(&hook_mu_);
        he.id = next_hook_id_++;
        he.pid = pid;
        he.name = name.empty() ? ("hook_" + std::to_string(he.id)) : name;
        he.mode = mode;
        he.target_addr = va;
        he.target_rva = (base && va >= base) ? (va - base) : 0;
        he.detour_addr = detour_or_val;
        he.trampoline_addr = tramp;
        he.orig_bytes = std::move(orig);
        he.active = true;
        hooks_.push_back(he);
    }
    out = he;
    LogHub::instance().push("daemon", "INFO", "Installed hook #" + std::to_string(he.id) +
                            " (" + he.mode + ") at " + hex_u64(va));
    return true;
}

bool MemEngine::remove_hook(uint64_t id, std::string& err_code, std::string& err_hint) {
    HookEntry target;
    bool found = false;
    {
        MutexGuard g(&hook_mu_);
        found = hookstate::claim_for_removal(hooks_, id, target);
    }
    if (!found) {
        err_code = "E_NOT_FOUND";
        err_hint = "Active hook #" + std::to_string(id) + " not found";
        return false;
    }
    std::string werr;
    if (!write_code_quiesced(target.pid, target.target_addr,
                             target.orig_bytes.data(), target.orig_bytes.size(), werr)) {
        {   // the bytes were not restored: the hook is still in place, so it must stay removable
            MutexGuard g(&hook_mu_);
            hookstate::release_claim(hooks_, id);
        }
        err_code = "E_MEM_WRITE";
        err_hint = werr + " (the hook is still installed; try again)";
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Removed hook #" + std::to_string(id));
    return true;
}

std::vector<HookEntry> MemEngine::list_hooks() const {
    MutexGuard g(&hook_mu_);
    return hooks_;
}

bool MemEngine::debug_pause(pid_t pid, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;
    if (kill(pid, SIGSTOP) != 0) { err_code = "E_SIGNAL"; err_hint = strerror(errno); return false; }
    return true;
}

bool MemEngine::debug_resume(pid_t pid, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;
    if (kill(pid, SIGCONT) != 0) { err_code = "E_SIGNAL"; err_hint = strerror(errno); return false; }
    return true;
}

static std::string format_regs_json(const struct reg& r, const struct fpreg* fp, uint64_t base) {
    uint64_t rip = static_cast<uint64_t>(r.r_rip);
    uint64_t rva = hookpolicy::rva_in_image(rip, base);
    std::string j = "{\"rip\":" + json_str(hex_u64(rip)) +
                    ",\"rva\":" + json_str(hex_u64(rva)) +
                    ",\"rax\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rax))) +
                    ",\"rbx\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rbx))) +
                    ",\"rcx\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rcx))) +
                    ",\"rdx\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rdx))) +
                    ",\"rsi\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rsi))) +
                    ",\"rdi\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rdi))) +
                    ",\"rbp\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rbp))) +
                    ",\"rsp\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rsp))) +
                    ",\"r8\":"  + json_str(hex_u64(static_cast<uint64_t>(r.r_r8))) +
                    ",\"r9\":"  + json_str(hex_u64(static_cast<uint64_t>(r.r_r9))) +
                    ",\"rflags\":" + json_str(hex_u64(static_cast<uint64_t>(r.r_rflags)));
    if (fp) {
        j += ",\"xmm_f32\":[";
        for (int i = 0; i < 8; ++i) {
            float fv = 0.0f;
            memcpy(&fv, fp->fpr_xacc[i], sizeof(float));
            if (i) j += ",";
            j += json_float(fv);
        }
        j += "]";
    }
    j += "}";
    return j;
}

bool MemEngine::debug_regs_json(pid_t pid, std::string& out_json, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH"; err_hint = strerror(errno); return false;
    }
    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }
    struct reg regs{};
    struct fpreg fpregs{};
    bool ok = (ps5_ptrace(PT_GETREGS, pid, reinterpret_cast<caddr_t>(&regs), 0) == 0);
    bool fp_ok = (ps5_ptrace(PT_GETFPREGS, pid, reinterpret_cast<caddr_t>(&fpregs), 0) == 0);
    detach_resume(pid);
    if (!ok) { err_code = "E_PTRACE_REGS"; err_hint = "PT_GETREGS failed"; return false; }
    out_json = format_regs_json(regs, fp_ok ? &fpregs : nullptr, get_image_base(pid));
    return true;
}

bool MemEngine::debug_step_json(pid_t pid, std::string& out_json, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH"; err_hint = strerror(errno); return false;
    }
    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }
    ps5_ptrace(PT_STEP, pid, reinterpret_cast<caddr_t>(1), 0);
    uint64_t step_deadline = monotonic_ms() + 2000;
    while (waitpid(pid, &status, WNOHANG) != pid) {
        if (monotonic_ms() > step_deadline) {
            kill(pid, SIGSTOP);
            waitpid(pid, &status, 0);
            break;
        }
        usleep(1000);
    }
    struct reg regs{};
    struct fpreg fpregs{};
    bool ok = (ps5_ptrace(PT_GETREGS, pid, reinterpret_cast<caddr_t>(&regs), 0) == 0);
    bool fp_ok = (ps5_ptrace(PT_GETFPREGS, pid, reinterpret_cast<caddr_t>(&fpregs), 0) == 0);
    detach_resume(pid);
    if (!ok) { err_code = "E_PTRACE_STEP"; err_hint = "PT_STEP/GETREGS failed"; return false; }
    out_json = format_regs_json(regs, fp_ok ? &fpregs : nullptr, get_image_base(pid));
    return true;
}

bool MemEngine::scan_pointers_json(pid_t pid, uint64_t target_addr, uint64_t max_offset, size_t max_results,
                                   std::string& out_json, std::string& err) {
    if (target_addr == 0) { err = "target_addr required"; return false; }
    if (max_offset > 0x10000) max_offset = 0x10000;
    if (max_results == 0 || max_results > 256) max_results = 64;

    uint64_t base = 0, img_sz = 0;
    base = get_image_base(pid, &img_sz);
    auto vmas = get_vm_map(pid);
    const size_t kChunk = 256 * 1024;
    std::vector<uint8_t> buf(kChunk);
    uint64_t lo = (target_addr > max_offset) ? (target_addr - max_offset) : 0;

    std::string arr = "[";
    size_t found = 0;

    for (const auto& v : vmas) {
        if (!is_scannable_vma(v, true)) continue;
        if (!(v.prot & KVME_PROT_WRITE)) continue;
        bool is_static = (base && v.start >= base && v.start < base + img_sz);
        for (uint64_t cur = v.start; cur < v.end && found < max_results; cur += kChunk) {
            size_t to_read = static_cast<size_t>(std::min<uint64_t>(kChunk, v.end - cur));
            std::string rerr;
            if (!read_mem(pid, cur, buf.data(), to_read, rerr)) continue;
            for (size_t i = 0; i + 8 <= to_read && found < max_results; i += 8) {
                uint64_t val = 0;
                memcpy(&val, buf.data() + i, 8);
                if (val >= lo && val <= target_addr) {
                    if (found) arr += ",";
                    ++found;
                    uint64_t ptr_addr = cur + i;
                    uint64_t off = target_addr - val;
                    arr += "{\"ptr_addr\":" + json_str(hex_u64(ptr_addr)) +
                           ",\"static\":" + std::string(is_static ? "true" : "false") +
                           ",\"rva\":" + json_str(is_static ? hex_u64(ptr_addr - base) : "0x0") +
                           ",\"points_to\":" + json_str(hex_u64(val)) +
                           ",\"offset\":" + json_str(hex_u64(off)) + "}";
                }
            }
        }
    }
    arr += "]";
    out_json = "{\"target\":" + json_str(hex_u64(target_addr)) +
               ",\"count\":" + std::to_string(found) +
               ",\"pointers\":" + arr + "}";
    return true;
}

bool MemEngine::debug_threads_json(pid_t pid, std::string& out_json, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH"; err_hint = strerror(errno); return false;
    }
    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }

    int num = ps5_ptrace(PT_GETNUMLWPS, pid, nullptr, 0);
    std::vector<lwpid_t> lwps(num > 0 ? static_cast<size_t>(num) : 0);
    if (num > 0) ps5_ptrace(PT_GETLWPLIST, pid, reinterpret_cast<caddr_t>(lwps.data()), num);

    uint64_t img_sz = 0;
    uint64_t base = get_image_base(pid, &img_sz);
    std::string arr = "[";
    for (size_t i = 0; i < lwps.size(); ++i) {
        struct reg regs{};
        ps5_ptrace(PT_GETREGS, lwps[i], reinterpret_cast<caddr_t>(&regs), 0);
        uint64_t rip = static_cast<uint64_t>(regs.r_rip);
        uint64_t rva = (base && rip >= base && rip < base + img_sz) ? (rip - base) : 0;
        if (i) arr += ",";
        arr += "{\"lwpid\":" + std::to_string(lwps[i]) +
               ",\"rip\":" + json_str(hex_u64(rip)) +
               ",\"rva\":" + json_str(hex_u64(rva)) +
               ",\"rsp\":" + json_str(hex_u64(static_cast<uint64_t>(regs.r_rsp))) +
               ",\"rbp\":" + json_str(hex_u64(static_cast<uint64_t>(regs.r_rbp))) + "}";
    }
    arr += "]";
    detach_resume(pid);
    out_json = "{\"pid\":" + std::to_string(pid) + ",\"count\":" + std::to_string(lwps.size()) + ",\"threads\":" + arr + "}";
    return true;
}

bool MemEngine::debug_backtrace_json(pid_t pid, int32_t lwpid, size_t max_frames,
                                     std::string& out_json, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;
    if (max_frames == 0 || max_frames > 32) max_frames = 16;

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH"; err_hint = strerror(errno); return false;
    }
    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }

    pid_t target_tid = (lwpid > 0) ? static_cast<pid_t>(lwpid) : pid;
    struct reg regs{};
    bool ok = (ps5_ptrace(PT_GETREGS, target_tid, reinterpret_cast<caddr_t>(&regs), 0) == 0);

    uint64_t base = 0, img_sz = 0;
    base = get_image_base(pid, &img_sz);
    auto vmas = get_vm_map(pid);
    auto is_exec_addr = [&](uint64_t a) -> bool {
        for (const auto& v : vmas) {
            if (a >= v.start && a < v.end && (v.prot & KVME_PROT_EXEC)) return true;
        }
        return false;
    };

    std::vector<uint64_t> frames;
    if (ok) {
        frames.push_back(static_cast<uint64_t>(regs.r_rip));
        // Walk RBP frame-pointer chain
        uint64_t rbp = static_cast<uint64_t>(regs.r_rbp);
        for (size_t i = 0; i < max_frames && rbp > 0x10000ULL && (rbp & 7ULL) == 0; ++i) {
            uint64_t pair[2]{};
            std::string rerr;
            if (!read_mem(pid, rbp, pair, sizeof(pair), rerr)) break;
            if (pair[1] == 0 || !is_exec_addr(pair[1])) break;
            frames.push_back(pair[1]);
            if (pair[0] <= rbp) break;
            rbp = pair[0];
        }
        // Fallback: scan top 256 bytes of stack for executable return pointers if frame pointers omitted
        if (frames.size() == 1) {
            uint64_t stack_words[32]{};
            std::string rerr;
            if (read_mem(pid, static_cast<uint64_t>(regs.r_rsp), stack_words, sizeof(stack_words), rerr)) {
                for (size_t i = 0; i < 32 && frames.size() < max_frames; ++i) {
                    if (is_exec_addr(stack_words[i])) frames.push_back(stack_words[i]);
                }
            }
        }
    }

    detach_resume(pid);
    if (!ok) { err_code = "E_PTRACE_REGS"; err_hint = "PT_GETREGS failed"; return false; }

    std::string arr = "[";
    for (size_t i = 0; i < frames.size(); ++i) {
        if (i) arr += ",";
        uint64_t a = frames[i];
        uint64_t rva = (base && a >= base && a < base + img_sz) ? (a - base) : 0;
        arr += "{\"frame\":" + std::to_string(i) + ",\"addr\":" + json_str(hex_u64(a)) +
               ",\"rva\":" + json_str(hex_u64(rva)) + "}";
    }
    arr += "]";
    out_json = "{\"pid\":" + std::to_string(pid) + ",\"frames\":" + arr + "}";
    return true;
}

bool MemEngine::debug_sw_breakpoint(pid_t pid, uint64_t addr, bool is_rva, uint32_t timeout_ms,
                                    std::string& out_json, std::string& err_code, std::string& err_hint) {
    ProcInfo pi;
    if (!get_process_info(pid, pi)) { err_code = "E_PROC_NOT_FOUND"; err_hint = "PID not found"; return false; }
    if (!SafetyGuard::instance().check_process_write_allowed(pid, pi.comm, pi.title_id, err_code, err_hint)) return false;

    uint64_t base = get_image_base(pid);
    uint64_t va = is_rva ? (base ? base + addr : 0) : addr;
    if (!executable_at(get_vm_map(pid), va)) {      // INT3 in data would change a value and never be hit
        err_code = "E_NOT_EXECUTABLE";
        err_hint = "No code at " + hex_u64(va);
        return false;
    }
    timeout_ms = std::min<uint32_t>(timeout_ms, kMaxTraceMs);

    MutexGuard g(&wp_mu_);
    if (ps5_ptrace(PT_ATTACH, pid, nullptr, 0) != 0) {
        err_code = "E_PTRACE_ATTACH"; err_hint = strerror(errno); return false;
    }
    int status = 0;
    if (!wait_attach_stop(pid, status)) {
        ps5_ptrace(PT_DETACH, pid, reinterpret_cast<caddr_t>(1), 0);
        kill(pid, SIGCONT);
        err_code = "E_PTRACE_TIMEOUT";
        err_hint = "target did not stop after PT_ATTACH; detached again";
        return false;
    }

    uint8_t orig_byte = 0, int3 = 0xCC;
    std::string rerr, werr;
    if (!read_mem(pid, va, &orig_byte, 1, rerr) || !write_mem_raw(pid, va, &int3, 1, werr)) {
        detach_resume(pid);
        err_code = "E_BP_WRITE"; err_hint = "Failed to write INT3 breakpoint"; return false;
    }

    ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), 0);
    uint64_t deadline = monotonic_ms() + (timeout_ms ? timeout_ms : 4000);
    bool hit = false;
    std::string hit_regs = "null";

    while (monotonic_ms() < deadline) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid && !WIFSTOPPED(status)) {
            err_code = "E_PROC_NOT_FOUND";
            err_hint = "The game ended while the breakpoint was set";
            return false;
        }
        if (r == pid) {
            int sig = WSTOPSIG(status);
            if (sig == SIGTRAP) {
                struct ptrace_lwpinfo lwp{};
                ps5_ptrace(PT_LWPINFO, pid, reinterpret_cast<caddr_t>(&lwp), sizeof(lwp));
                struct reg regs{};
                struct fpreg fpregs{};
                if (ps5_ptrace(PT_GETREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&regs), 0) == 0) {
                    // Rewind RIP back by 1 byte onto the restored instruction!
                    if (static_cast<uint64_t>(regs.r_rip) == va + 1) {
                        regs.r_rip = static_cast<int64_t>(va);
                        ps5_ptrace(PT_SETREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&regs), 0);
                    }
                    bool fp_ok = (ps5_ptrace(PT_GETFPREGS, lwp.pl_lwpid, reinterpret_cast<caddr_t>(&fpregs), 0) == 0);
                    hit_regs = format_regs_json(regs, fp_ok ? &fpregs : nullptr, base);
                    hit = true;
                }
                break;
            }
            ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), sig);
        } else {
            usleep(5000);
        }
    }

    // Always restore the original byte first, then consume the traps of other threads
    // that ran into the same INT3, rewinding each onto the restored instruction.
    bool restored = false;
    for (int i = 0; i < 5 && !restored; ++i) {
        if (i) usleep(2000);
        restored = write_mem_raw(pid, va, &orig_byte, 1, werr);
    }
    if (hit) ps5_ptrace(PT_CONTINUE, pid, reinterpret_cast<caddr_t>(1), 0);
    stop_and_drain(pid, [&] {
        struct ptrace_lwpinfo other{};
        ps5_ptrace(PT_LWPINFO, pid, reinterpret_cast<caddr_t>(&other), sizeof(other));
        struct reg oregs{};
        if (ps5_ptrace(PT_GETREGS, other.pl_lwpid, reinterpret_cast<caddr_t>(&oregs), 0) == 0 &&
            static_cast<uint64_t>(oregs.r_rip) == va + 1) {
            oregs.r_rip = static_cast<int64_t>(va);
            ps5_ptrace(PT_SETREGS, other.pl_lwpid, reinterpret_cast<caddr_t>(&oregs), 0);
        }
    });
    detach_resume(pid);

    out_json = "{\"hit\":" + std::string(hit ? "true" : "false") +
               ",\"addr\":" + json_str(hex_u64(va)) +
               ",\"restored\":" + (restored ? "true" : "false") + ",\"regs\":" + hit_regs + "}";
    if (!restored) {
        err_code = "E_BP_RESTORE";
        err_hint = "The breakpoint could not be taken out again: close the game";
        return false;
    }
    return true;
}

std::string MemEngine::list_open_files_json(pid_t pid) const {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_FILEDESC, pid};
    size_t sz = 0;
    std::vector<uint8_t> buf;
    size_t actual = 0;
    bool have_fd_table = sysctl(mib, 4, nullptr, &sz, nullptr, 0) == 0 && sz > 0;
    if (have_fd_table) {
        buf.resize(sz + 4096);
        actual = buf.size();
        have_fd_table = sysctl(mib, 4, buf.data(), &actual, nullptr, 0) == 0;
    }
    if (!have_fd_table) {
        // This firmware hides the fd table: report every file the process has mapped (archives, modules,
        // memory-mapped assets) from the VM map instead. "fd" is -1 because the descriptor number is unknown.
        std::set<std::string> seen;
        std::string out = "[";
        for (const auto& v : get_vm_map(pid)) {
            if (v.name.empty() || v.name[0] != '/' || !seen.insert(v.name).second) continue;
            if (seen.size() > 256) break;
            if (out.size() > 1) out += ",";
            out += "{\"fd\":-1,\"type\":" + std::to_string(v.type) + ",\"source\":\"vmmap\",\"path\":" + json_str(v.name) + "}";
        }
        return out + "]";
    }

    std::string arr = "[";
    bool first = true;
    size_t off = 0, count = 0;
    while (off + sizeof(int) <= actual && count < 128) {
        auto* kf = reinterpret_cast<const struct kinfo_file*>(buf.data() + off);
        if (kf->kf_structsize <= 0) break;
        if (static_cast<size_t>(kf->kf_structsize) > offsetof(struct kinfo_file, kf_path)) {
            size_t maxp = static_cast<size_t>(kf->kf_structsize) - offsetof(struct kinfo_file, kf_path);
            size_t plen = strnlen(kf->kf_path, maxp);
            if (plen > 0) {
                if (!first) arr += ",";
                first = false;
                ++count;
                arr += "{\"fd\":" + std::to_string(kf->kf_fd) +
                       ",\"type\":" + std::to_string(kf->kf_type) +
                       ",\"path\":" + json_str(std::string(kf->kf_path, plen)) + "}";
            }
        }
        off += static_cast<size_t>(kf->kf_structsize);
    }
    arr += "]";
    return arr;
}

} // namespace ps5mod
