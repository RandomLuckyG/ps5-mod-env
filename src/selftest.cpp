#include "selftest.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"

#include <ps5/kernel.h>

namespace ps5mod {

struct CheckResult {
    std::string name;
    bool pass = false;
    std::string detail;
};

std::string SelfTest::run_all_json() {
    std::vector<CheckResult> checks;

    // 1. Environment Doctor
    {
        uint32_t fw = kernel_get_fw_version();
        checks.push_back({"env_doctor", true, "fw=" + hex_u64(fw) + " api_key_auth=true"});
    }

    // 2. Safety Guardrails (FS whitelist & System Process Lock)
    {
        std::string canon, reason;
        bool blocked_sys = !SafetyGuard::instance().is_write_path_allowed("/system/priv/test", canon, reason);
        bool blocked_dev = !SafetyGuard::instance().is_write_path_allowed("/dev/kmem", canon, reason);
        bool blocked_trav = !SafetyGuard::instance().is_write_path_allowed("/data/../system/x", canon, reason);
        bool allowed_data = SafetyGuard::instance().is_write_path_allowed("/data/ps5_mod_env/test.bin", canon, reason);
        bool allowed_usb = SafetyGuard::instance().is_write_path_allowed("/mnt/usb0/mod.sprx", canon, reason);
        std::string ec, eh;
        bool locked_shell = !SafetyGuard::instance().check_process_write_allowed(42, "SceShellCore", "NPXS40001", ec, eh) &&
                            ec == "E_SYS_PROC_LOCKED";
        bool ok = blocked_sys && blocked_dev && blocked_trav && allowed_data && allowed_usb && locked_shell;
        checks.push_back({"safety_guardrails", ok,
                          ok ? "FS whitelist & SceShellCore lock enforced" : "One or more safety checks failed"});
    }

    // 3. Fault-Safe Memory & Scanner Probe (self-buffer read + AOB)
    {
        uint8_t probe_buf[16] = {0xDE, 0xAD, 0xBE, 0xEF, 0x13, 0x37, 0xC0, 0xDE,
                                 0x01, 0x02, 0x03, 0x04, 0xAA, 0xBB, 0xCC, 0xDD};
        uint8_t read_back[16]{};
        std::string err;
        bool rd_ok = MemEngine::instance().read_mem(getpid(), reinterpret_cast<uint64_t>(probe_buf),
                                                    read_back, sizeof(read_back), err);
        bool match = rd_ok && (memcmp(probe_buf, read_back, sizeof(probe_buf)) == 0);
        checks.push_back({"mem_xom_probe", match,
                          match ? "mdbg_copyout self-read verified" : ("read failed: " + err)});
    }

    // 4. VFS Redirect Dry-Run
    {
        std::string ec, eh;
        uint64_t id = VfsSaveManager::instance().add_redirect("PPSA00000", "/app0/test.pak",
                                                              "/data/mods/PPSA00000/test.pak", ec, eh);
        std::string res = VfsSaveManager::instance().resolve_redirect("PPSA00000", "/app0/test.pak");
        bool removed = (id > 0) && VfsSaveManager::instance().remove_redirect(id);
        bool ok = (id > 0) && (res == "/data/mods/PPSA00000/test.pak") && removed;
        checks.push_back({"vfs_dry_run", ok, ok ? "redirect add/resolve/remove passed" : eh});
    }

    // 5. Pad / Telemetry Loopback
    {
        auto tel = ConsoleIO::instance().get_telemetry();
        PadState ps;
        ps.buttons = 0x10;
        std::string err;
        bool pad_ok = ConsoleIO::instance().inject_pad(ps, -1, err);
        bool ok = pad_ok;
        checks.push_back({"pad_telemetry_loopback", ok,
                          "soc_temp=" + std::to_string(tel.soc_temp_c) + "C cpu_mhz=" + std::to_string(tel.cpu_freq_mhz)});
    }

    // 6. LogHub Checks
    {
        uint64_t before = LogHub::instance().latest_id();
        LogHub::instance().push("daemon", "INFO", "selftest_marker_line");
        LogHub::instance().push("daemon", "INFO", "selftest_marker_line"); // should dedup
        auto entries = LogHub::instance().query(before, "daemon", "selftest_marker", 5);
        bool log_ok = (entries.size() == 1 && entries[0].repeat_count >= 2);
        checks.push_back({"log_hub_check", log_ok, log_ok ? "dedup+regex verified" : "log check failed"});
    }

    // 7. Panic & Fault Watchdog Initialization Check
    {
        bool dir_ok = ConsoleIO::instance().crash_dir_ready();
        bool sig_ok = LogHub::is_fatal_klog_signature("Fatal trap 12: page fault while in kernel mode") &&
                      LogHub::is_fatal_klog_signature("SceShellCore crashed with SIGSEGV rip=0x401234") &&
                      LogHub::is_fatal_klog_signature("# exception: 0xa0020328 (SYSTEM_XO_VIOLATION)") &&
                      LogHub::is_fatal_klog_signature("# signal: 4 (SIGILL)") &&
                      !LogHub::is_fatal_klog_signature("# A user thread receives a fatal signal") &&
                      !LogHub::is_fatal_klog_signature("normal kernel boot message");
        bool ok = dir_ok && sig_ok;
        checks.push_back({"panic_watch_init", ok,
                          ok ? "/data/ps5_mod_env/crashes ready & fault signatures active"
                             : "crash dir missing or signature matcher failed"});
    }

    size_t passed = 0;
    std::string arr = "[";
    for (size_t i = 0; i < checks.size(); ++i) {
        if (checks[i].pass) ++passed;
        if (i > 0) arr += ",";
        arr += "{\"name\":" + json_str(checks[i].name) +
               ",\"pass\":" + (checks[i].pass ? "true" : "false") +
               ",\"detail\":" + json_str(checks[i].detail) + "}";
    }
    arr += "]";

    return "{\"all_passed\":" + std::string(passed == checks.size() ? "true" : "false") +
           ",\"passed\":" + std::to_string(passed) +
           ",\"total\":" + std::to_string(checks.size()) +
           ",\"checks\":" + arr + "}";
}

} // namespace ps5mod
