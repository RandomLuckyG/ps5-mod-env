#pragma once

#include "common.hpp"
#include "game_run.hpp"
#include "pad_session.hpp"
#include <sys/types.h>

namespace ps5mod {

struct PadState {
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
    uint8_t l2 = 0, r2 = 0;
    uint32_t hold_ms = 100;
};

struct PadMacroEvent {
    uint64_t delay_ms = 0;
    PadState state;
};

struct TelemetrySnapshot {
    int soc_temp_c = 0;
    int cpu_temp_c = 0;
    uint64_t cpu_freq_mhz = 0;
    uint64_t game_rss_bytes = 0;
    uint64_t game_vsize_bytes = 0;
    uint32_t fw_version = 0;
};

struct CaptureResult {
    std::string format; // "jxr", "raw", "ppm"
    std::string path;
    uint64_t frame_hash = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t age_s = 0;   // age of the screenshot file
    bool fresh = false;   // true only if this call produced a new screenshot
    std::vector<uint8_t> bytes;
};

struct CrashReport {
    bool has_crash = false;
    uint64_t ts_ms = 0;
    pid_t pid = -1;
    std::string proc_name;
    std::string title_id;
    uint64_t fault_rip = 0;
    uint64_t fault_rva = 0;
    std::string registers;
    std::string klog_excerpt;
    std::string report_path;
    std::string signal_text;     // "signal 4 (SIGILL)" or "exception 0x... (SYSTEM_XO_VIOLATION)" from the kernel dump
    uint64_t fault_addr = 0;     // data/code address the CPU faulted on, when the kernel gives one
    std::string fault_module;    // module that holds the fault address (or rip)
    std::string saved_logs;      // folder with copies of the log files a client registered (POST /crash/logs)
};

class ConsoleIO {
public:
    static ConsoleIO& instance();

    void start();
    void stop();

    // Console & game lifecycle (full control)
    bool kill_game(pid_t pid, std::string& err);
    // state_out: when the console refuses because a title runs or comes up, a name for it ("already_running", ...)
    bool launch_game(const std::string& title_id, std::string& err, std::string* state_out = nullptr);
    bool suspend_game(pid_t pid, std::string& err);
    bool resume_game(pid_t pid, std::string& err);
    bool restart_game(std::string& err);
    bool reboot_console(std::string& err);
    bool shutdown_console(std::string& err);
    // Restarts SceShellUI (the home screen); the system starts it again by itself. Refused while a game runs.
    bool refresh_home(pid_t& new_pid, std::string& err);
    std::string list_installed_apps_json() const;
    bool install_pkg(const std::string& pkg_path, std::string& err, const std::string& ex_uri = "", const std::string& content_id = "");
    static bool sony_function_present(int group, const char* sym);
    bool install_title_dir(const std::string& title_id, const std::string& base_dir, std::string& err);
    bool send_local_payload(const std::string& payload_path, uint16_t port, uint16_t& used_port_out, std::string& err);
    std::string get_storage_json() const;

    // Crash/hang & Panic Watchdog
    CrashReport last_crash() const;
    GameRun game_run() const;   // which game runs and how the last one ended (refreshed twice a second)
    void on_fatal_klog_line(const std::string& trigger_line);
    bool crash_dir_ready() const;
    void note_kernel_dump(const std::string& first_line);   // called by the log reader; builds nothing

    // Virtual DualSense controller (OS-level libScePad virtual device + IPC fallback)
    // One virtual pad at a time, kept connected between steps. open_pad uses the one that is there; opens and closes wait
    // for each other, so two clients (or a client that tries again) never create two devices. Answer: "" or an error code.
    struct PadOpen {
        std::string owner;       // other clients get E_BUSY until it is closed
        bool takeover = false;   // tell the person, disconnect their controller, give way when they connect it again
        bool again = false;      // the person agreed after E_USER_HAS_PAD
        bool lease = false;      // opened for a screenshot or a macro: closed after 10 minutes without use
    };
    std::string open_pad(const PadOpen& o, bool& was_open, std::string& detail);
    std::string close_pad(const std::string& owner, bool force);
    std::string reset_pad(const PadOpen& o, std::string& detail);
    std::string check_pad_use(const std::string& owner);   // before a press
    bool pad_open() const;
    bool user_has_pad();
    void note_pad_line(const std::string& klog_line);
    void close_virtual_pad();
    std::string pad_diag_json(int seconds, bool add_device, int32_t insert_handle, uint32_t buttons = 0, int hold_ms = 150);
    bool bind_virtual_pad(uint64_t device_id, int32_t user_id, std::string& detail_out);
    bool evict_pad_device(uint64_t device_id, std::string& detail_out);
    bool inject_pad(const PadState& st, int32_t user_id, std::string& err);
    bool start_pad_record();
    std::vector<PadMacroEvent> stop_pad_record();
    bool replay_pad_macro(const std::vector<PadMacroEvent>& events, int32_t user_id, std::string& err);
    PadState current_pad_state() const;
    std::string vpad_status_json() const;

    // Framebuffer / screenshot capture (supports zero-interaction programmatic trigger)
    bool trigger_live_screenshot(std::string& detail_out);
    bool capture_screen(bool hash_only, int crop_x, int crop_y, int crop_w, int crop_h,
                        CaptureResult& out, std::string& err, bool trigger_new = false);
    uint64_t last_frame_hash() const;

    // Telemetry & persistent text overlay
    TelemetrySnapshot get_telemetry() const;
    bool set_overlay(bool enabled, const std::string& text, int x, int y);
    std::string get_overlay_json() const;

    // Service port detector (klogsrv 3232, ps5debug 744, ftpsrv 1337/2121, ps-patch-system 23900)
    std::string detect_services_json() const;

private:
    ConsoleIO() = default;
    static void* watchdog_thread_fn(void* arg);
    void watchdog_loop();
    bool init_virtual_pad(std::string& detail_out);   // pad_open_mu_ held
    void drop_virtual_pad();                          // pad_open_mu_ held
    void pad_tick();
    static bool find_latest_capture_file(std::string& path_out, time_t* mtime_out = nullptr);

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::atomic<bool> running_{false};
    pthread_t watchdog_tid_{};

    pid_t watched_pid_ = -1;
    std::string watched_proc_;
    std::string watched_title_;
    uint64_t watched_base_ = 0;
    uint64_t last_klog_id_ = 0;
    uint64_t last_panic_flush_ms_ = 0;
    CrashReport last_crash_;
    GameRun run_;               // guarded by mu_
    int game_misses_ = 0;       // watchdog only
    // A kernel crash dump arrives line by line over about a second. The log reader only notes its first line; the
    // watchdog builds the report once the log has been quiet for a moment (guarded by mu_).
    std::string pending_dump_line_;
    uint64_t pending_dump_ms_ = 0;
    uint64_t pending_dump_last_id_ = 0;
    uint64_t pending_dump_quiet_since_ms_ = 0;

    pthread_mutex_t pad_open_mu_ = PTHREAD_MUTEX_INITIALIZER;   // one open or close at a time; taken before pad_mu_
    mutable pthread_mutex_t pad_mu_ = PTHREAD_MUTEX_INITIALIZER;
    PadDevices pad_devices_;    // guarded by pad_mu_
    PadSession pad_session_;    // guarded by pad_mu_
    uint64_t pad_run_ = 0;      // watchdog only

    PadState pad_state_;
    bool recording_ = false;
    uint64_t record_last_ms_ = 0;
    std::vector<PadMacroEvent> recorded_macro_;

    uint64_t last_frame_hash_ = 0;
    bool overlay_enabled_ = false;
    std::string overlay_text_;
    int overlay_x_ = 32;
    int overlay_y_ = 32;
};

} // namespace ps5mod
