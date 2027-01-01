#pragma once

#include <memory>
#include "scan_snapshot.hpp"
#include <functional>

#include "common.hpp"
#include <sys/types.h>

namespace ps5mod {

struct ProcInfo {
    pid_t pid = -1;
    pid_t ppid = 0;
    uint32_t app_id = 0;
    std::string title_id;
    std::string app_ver;
    std::string comm;
    std::string state;
    uint64_t rss_bytes = 0;
    uint64_t vsize_bytes = 0;
    uint64_t image_base = 0;
    uint64_t image_size = 0;
};

struct VmaEntry {
    uint64_t start = 0;
    uint64_t end = 0;
    uint64_t offset = 0;
    int prot = 0;
    int flags = 0;
    int type = 0;
    std::string name;
};

struct FreezeEntry {
    uint64_t id = 0;
    pid_t pid = -1;
    uint64_t addr = 0;
    std::vector<uint8_t> bytes;
    bool active = true;
};

struct ScanResult {
    uint64_t addr = 0;
    uint64_t rva = 0;
    std::vector<uint8_t> value;
};

// Reported by /scan/value: how much of memory the last scan covered and whether a limit cut it short.
struct ScanStats {
    bool truncated = false;          // a cap (disk cap for snapshots, candidate cap for lists) stopped the scan early
    uint64_t scanned_bytes = 0;
    uint64_t scannable_bytes = 0;
    uint64_t cap_bytes = 0;          // snapshot disk cap (0 for list scans)
    uint64_t candidates = 0;
    std::string engine = "none";     // "snapshot" (disk spill) or "list"
    std::string stop_reason;         // "cap", "time_limit", "cancelled" or empty
};

struct WatchpointHit {
    uint64_t ts_ms = 0;
    pid_t pid = -1;
    int32_t lwpid = 0;
    uint64_t rip = 0;
    uint64_t rva = 0;
    uint64_t watched_addr = 0;
    int slot = 0;
    uint64_t rax = 0, rbx = 0, rcx = 0, rdx = 0;
    uint64_t rsi = 0, rdi = 0, rbp = 0, rsp = 0;
    uint64_t r8 = 0, r9 = 0, r10 = 0, r11 = 0;
    float xmm_f32[8]{};
    double xmm_f64[8]{};
    std::string insn_hex; // 16 bytes at rip for 0-roundtrip host disassembly
};

struct CallLogEntry {
    uint64_t ts_ms = 0;
    pid_t pid = -1;
    uint64_t fn_addr = 0;
    uint64_t args[6]{};
    uint64_t ret = 0;
    bool ok = false;
};

struct HookEntry {
    uint64_t id = 0;
    pid_t pid = -1;
    std::string name;
    std::string mode; // "detour", "ret_int", "ret_float"
    uint64_t target_addr = 0;
    uint64_t target_rva = 0;
    uint64_t detour_addr = 0;
    uint64_t trampoline_addr = 0;
    std::vector<uint8_t> orig_bytes;
    bool active = true;
};

class MemEngine {
public:
    static MemEngine& instance();

    void start();
    void stop();

    // Process & VM_MAP inspection
    std::vector<ProcInfo> list_processes() const;
    bool get_process_info(pid_t pid, ProcInfo& out) const;
    bool get_active_game(ProcInfo& out) const;
    bool is_process_alive(pid_t pid) const;
    std::string process_state(pid_t pid) const;  // "RUN", "SLEEP", "ZOMB", ... or "" when the pid does not exist
    std::string read_app_version(const std::string& title_id) const;

    std::vector<VmaEntry> get_vm_map(pid_t pid) const;
    bool address_in_device_vma(pid_t pid, uint64_t addr, uint64_t len) const;
    static void set_scan_include_image(bool on);
    static uint64_t scan_skipped_image_bytes();
    static void set_scan_range(uint64_t lo, uint64_t hi);  // 0,0 = whole process
    static bool set_device_reads(bool on);  // per-thread opt-in for /mem/read allow_device
    std::string list_modules_json(pid_t pid) const;
    bool resolve_module_symbol(pid_t pid, const std::string& mod_name, const std::string& sym,
                               bool is_nid, uint64_t& addr_out, std::string& err) const;
    std::string dissect_struct_json(pid_t pid, uint64_t addr, size_t size, bool diff_prev,
                                    bool& ok_out, std::string& err_out);
    uint64_t get_image_base(pid_t pid, uint64_t* size_out = nullptr) const;
    uint64_t resolve_addr(pid_t pid, uint64_t addr, bool is_rva) const;

    // XOM-safe memory R/W
    bool read_mem(pid_t pid, uint64_t addr, void* out, size_t len, std::string& err) const;
    bool range_mapped(pid_t pid, uint64_t addr, size_t len) const;
    bool read_mem_raw(pid_t pid, uint64_t addr, void* out, size_t len, std::string& err) const;
    // Overwrites code while the game's threads are stopped (ptrace) and no thread sits inside the new bytes; retries a
    // few times, falls back to a plain write (with a log line) when the threads cannot be stopped.
    bool write_code_quiesced(pid_t pid, uint64_t addr, const void* data, size_t len, std::string& err);
    bool write_mem(pid_t pid, uint64_t addr, const void* data, size_t len,
                   std::string& err_code, std::string& err_hint);
    bool write_mem_raw(pid_t pid, uint64_t addr, const void* data, size_t len, std::string& err);

    // Live eboot.bin dump (XOM-safe VMA reconstruction)
    // Streams the whole eboot image in chunks (a retail image can exceed 500 MB)
    using DumpSink = std::function<bool(const uint8_t*, size_t)>;
    bool dump_eboot(pid_t pid, uint64_t& base_out, uint64_t& size_out,
                    const DumpSink& sink, std::string& err) const;

    // Freeze manager
    uint64_t add_freeze(pid_t pid, uint64_t addr, const std::vector<uint8_t>& bytes,
                        std::string& err_code, std::string& err_hint);
    bool remove_freeze(uint64_t id);
    void clear_freezes(pid_t pid = -1);
    void on_game_exited(pid_t pid);   // its freezes and hooks are gone with it
    std::vector<FreezeEntry> list_freezes() const;

    // Milestone 2: Turbo Scanner, DR0-DR7 Watchpoints, Private Trampoline Cave, Remote ABI Caller
    bool scan_exact(pid_t pid, const std::vector<uint8_t>& pattern, const std::vector<uint8_t>& mask,
                    size_t max_results, bool skip_gpu_vma, std::vector<ScanResult>& out, std::string& err,
                    bool include_device = false);
    bool scan_value(pid_t pid, const std::string& mode, const std::string& vtype,
                    const std::string& val_a, const std::string& val_b,
                    size_t max_results, std::vector<ScanResult>& out, std::string& err,
                    bool include_device = false, uint64_t snapshot_cap_bytes = 0, uint64_t time_limit_s = 0);
    // Stops a running scan at its next chunk (does not wait for the scan lock first), then clears the scan state.
    void scan_reset();
    size_t scan_cached_count() const;
    ScanStats scan_last_stats() const;
    // Deletes leftover scan snapshot files (startup, shutdown).
    void scan_cleanup_dir();

    bool set_watchpoint(pid_t pid, uint64_t addr, int size_bytes, const std::string& access_type,
                        uint32_t timeout_ms, std::vector<WatchpointHit>& hits,
                        std::string& err_code, std::string& err_hint);
    bool clear_all_watchpoints(pid_t pid);

    bool alloc_private_trampoline(pid_t pid, size_t size_bytes, uint64_t& addr_out,
                                  std::string& err_code, std::string& err_hint);
    // Unmaps a region previously returned by alloc_private_trampoline (remote munmap).
    bool free_private_region(pid_t pid, uint64_t addr, size_t size_bytes, std::string& err);
    // Same as alloc_private_trampoline, but the page must land within +-2 GB of near_addr (needed for rel32 jumps from game code)
    bool alloc_trampoline_near(pid_t pid, size_t size_bytes, uint64_t near_addr, uint64_t& addr_out,
                               std::string& err_code, std::string& err_hint);
    uint64_t find_trap_padding(pid_t pid);
// On a fault or timeout, *fault_json (when given) receives the signal, fault address and registers.
    bool remote_call(pid_t pid, uint64_t fn_addr, const uint64_t args[6],
                     uint64_t& ret_out, std::string& err_code, std::string& err_hint,
                     std::string* fault_json = nullptr);
    std::vector<CallLogEntry> get_call_log(size_t limit = 64) const;

    // Inline Hook / Detour Manager (uses private 16KB RX trampoline, zero shared cave collisions)
    bool install_hook(pid_t pid, const std::string& name, uint64_t target_addr, bool is_rva,
                      const std::string& mode, uint64_t detour_or_val, double float_val,
                      HookEntry& out, std::string& err_code, std::string& err_hint, bool allow_unknown_prologue = false);
    bool remove_hook(uint64_t id, std::string& err_code, std::string& err_hint);
    std::vector<HookEntry> list_hooks() const;

    // Debugger controls: pause / resume / regs / single-step / threads / backtrace / INT3 bp / open files
    bool debug_pause(pid_t pid, std::string& err_code, std::string& err_hint);
    bool debug_resume(pid_t pid, std::string& err_code, std::string& err_hint);
    bool debug_regs_json(pid_t pid, std::string& out_json, std::string& err_code, std::string& err_hint);
    bool debug_step_json(pid_t pid, std::string& out_json, std::string& err_code, std::string& err_hint);
    bool debug_threads_json(pid_t pid, std::string& out_json, std::string& err_code, std::string& err_hint);
    bool debug_backtrace_json(pid_t pid, int32_t lwpid, size_t max_frames,
                              std::string& out_json, std::string& err_code, std::string& err_hint);
    bool debug_sw_breakpoint(pid_t pid, uint64_t addr, bool is_rva, uint32_t timeout_ms,
                             std::string& out_json, std::string& err_code, std::string& err_hint);
    std::string list_open_files_json(pid_t pid) const;

    // Fast In-ELF Pointer Scanner (finds pointers to [target - max_off .. target])
    bool scan_pointers_json(pid_t pid, uint64_t target_addr, uint64_t max_offset, size_t max_results,
                            std::string& out_json, std::string& err);

private:
    MemEngine() = default;
    static void* freeze_thread_fn(void* arg);
    void freeze_loop();
    static bool is_scannable_vma(const VmaEntry& v, bool skip_gpu, bool include_device = false);

    mutable pthread_mutex_t freeze_mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::vector<FreezeEntry> freezes_;
    uint64_t next_freeze_id_ = 1;
    std::atomic<bool> running_{false};
    pthread_t freeze_tid_{};

    bool scan_value_locked(pid_t pid, const std::string& mode, const std::string& vtype,
                           const std::string& val_a, const std::string& val_b,
                           size_t max_results, std::vector<ScanResult>& out, std::string& err,
                           bool include_device, uint64_t snapshot_cap_bytes);
    void scan_publish();   // copies the scan numbers under stat_mu_ so status reads never wait for a running scan
    mutable pthread_mutex_t scan_mu_ = PTHREAD_MUTEX_INITIALIZER;   // held for the whole duration of a scan
    mutable pthread_mutex_t stat_mu_ = PTHREAD_MUTEX_INITIALIZER;   // short; guards pub_stats_ / pub_cached_
    std::atomic<bool> scan_cancel_{false};
    scansnap::Control* scan_ctl_ = nullptr;   // only used while scan_mu_ is held
    ScanStats pub_stats_;
    size_t pub_cached_ = 0;
    pid_t scan_pid_ = -1;
    std::string scan_vtype_;
    std::vector<ScanResult> scan_cache_;
    std::unique_ptr<scansnap::Snapshot> snap_;
    ScanStats scan_stats_;

    mutable pthread_mutex_t call_mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::vector<CallLogEntry> call_log_;

    mutable pthread_mutex_t wp_mu_ = PTHREAD_MUTEX_INITIALIZER;

    mutable pthread_mutex_t dissect_mu_ = PTHREAD_MUTEX_INITIALIZER;
    uint64_t last_dissect_addr_ = 0;
    std::vector<uint8_t> last_dissect_bytes_;

    mutable pthread_mutex_t hook_mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::vector<HookEntry> hooks_;
    uint64_t next_hook_id_ = 1;
};

} // namespace ps5mod
