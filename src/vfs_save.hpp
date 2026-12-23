#pragma once

#include "common.hpp"

namespace ps5mod {

struct VfsRedirect {
    uint64_t id = 0;
    std::string title_id;
    std::string original_path;
    std::string target_path;
    bool enabled = true;
};

// backup_save() reports this (prefix of err) when the title simply has no save data: not a failure.
constexpr const char* kNoSaveFilesMsg = "No save files found";

class VfsSaveManager {
public:
    static VfsSaveManager& instance();

    // VFS redirect table (/data/mods/<TitleID>/...)
    uint64_t add_redirect(const std::string& title_id, const std::string& orig_path,
                          const std::string& target_path, std::string& err_code, std::string& err_hint);
    bool remove_redirect(uint64_t id);
    void clear_redirects(const std::string& title_id = "");
    std::vector<VfsRedirect> list_redirects() const;
    std::string resolve_redirect(const std::string& title_id, const std::string& path) const;

    // Save backup & restore
    // Test aid, set once at start from the config (validated by effective_backup_root); backups only.
    static void set_backup_root(const std::string& root);
    // `unchanged` (optional) is set when the save is identical to the newest earlier backup: that backup's folder is
    // returned and the copy made now is removed (only that fresh copy; existing backups are never deleted).
    bool backup_save(const std::string& title_id, std::string& backup_dir_out, std::string& err,
                     bool* unchanged = nullptr);
    bool restore_save(const std::string& title_id, const std::string& snapshot_name, std::string& err);
    std::vector<std::string> list_backups(const std::string& title_id) const;

private:
    VfsSaveManager() = default;
    static bool copy_dir_recursive(const std::string& src, const std::string& dst, size_t& files_copied);

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::vector<VfsRedirect> redirects_;
    uint64_t next_id_ = 1;
};

} // namespace ps5mod
