#pragma once

#include "common.hpp"
#include <sys/types.h>

namespace ps5mod {

struct InjectedModule {
    uint64_t id = 0;
    pid_t pid = -1;
    std::string title_id;
    std::string path;
    std::string method; // "sceKernelLoadStartModule" or "manual_map"
    int32_t handle = 0;
    uint64_t base_addr = 0;
    uint64_t injected_at_ms = 0;
    bool healthy_500ms = false;
    bool healthy_3000ms = false;
};

struct PatchEntry {
    uint64_t id = 0;
    pid_t pid = -1;
    std::string title_id;
    std::string name;
    uint64_t addr = 0;
    uint64_t rva = 0;
    std::vector<uint8_t> orig_bytes;
    std::vector<uint8_t> new_bytes;
    bool active = false;
    bool is_probe = false;
    uint64_t probe_revert_at_ms = 0;
};

class Injector {
public:
    static Injector& instance();

    void start();
    void stop();

    // SPRX / PRX injection (sceKernelLoadStartModule primary + manual ELF mapping fallback)
    bool inject_sprx(pid_t pid, const std::string& sprx_path, bool force_manual_map, bool system_only,
                     InjectedModule& out, std::string& err_code, std::string& err_hint, std::string& sce_error);
    std::vector<InjectedModule> list_injected() const;

    // Unified Patch Engine (apply, probe with auto-revert, rollback, clear_cache)
    bool apply_patch(pid_t pid, const std::string& name, uint64_t addr, bool is_rva,
                     const std::vector<uint8_t>& orig_expected,
                     const std::vector<uint8_t>& new_bytes,
                     const std::string& aob_fallback,
                     uint32_t probe_ms,
                     PatchEntry& out, std::string& err_code, std::string& err_hint);
    bool rollback_patch(uint64_t id, std::string& err_code, std::string& err_hint);
    void on_game_exited(pid_t pid);   // its patches are gone with it
    size_t rollback_all(pid_t pid = -1);
    void clear_patch_cache();
    std::vector<PatchEntry> list_patches() const;

    // XML patches (PS Patch System / GoldHEN / VI-Patch format). names == nullptr applies the saved
    // selection (plus isEnabled="true" blocks); {"*"} applies every block that matches the game version.
    bool load_xml_prospero(pid_t pid, const std::string& title_id, const std::vector<std::string>* names,
                           size_t& applied_count, std::string& report_json,
                           std::string& err_code, std::string& err_hint);
    std::string xml_list_json(const std::string& title_id, const std::string& app_ver);
    bool xml_set_enabled(const std::string& title_id, const std::string& name, bool enabled, std::string& err);

private:
    Injector() = default;
    static void* watchdog_thread_fn(void* arg);
    void watchdog_loop();

    bool check_loader_ready(pid_t pid, std::string& err_hint) const;
    bool manual_map_elf(pid_t pid, const std::vector<uint8_t>& elf_bytes,
                        uint64_t& base_out, std::string& err_code, std::string& err_hint);

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::vector<InjectedModule> modules_;
    std::vector<PatchEntry> patches_;
    uint64_t next_mod_id_ = 1;
    uint64_t next_patch_id_ = 1;
    std::atomic<bool> running_{false};
    pthread_t watchdog_tid_{};
};

} // namespace ps5mod
