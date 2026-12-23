#pragma once
// Applies VFS redirects (enabled mod packages + manual /vfs/add entries for the running title) to the running game by
// putting the detour of vfs_hook.hpp on libkernel `open`. OFF by default: config.json "vfs_apply": true is required.
//
// Limits that are real and documented: the game keeps files open, so a redirect only works for files the game has not
// opened yet; the hook is therefore installed as soon as a new game process appears (ConsoleIO watchdog). One game at a
// time. The 16 KB cave stays mapped after a hook is removed (a thread may still be inside it), it is freed when the game exits.
#include "common.hpp"
#include "vfs_hook.hpp"

namespace ps5mod {

struct VfsApplyStatus {
    bool enabled = false;      // config.json vfs_apply
    bool active = false;       // a hook is installed
    pid_t pid = 0;
    std::string title_id;
    uint64_t hook_id = 0;
    uint64_t cave = 0;
    size_t redirects = 0;
    uint64_t hits = 0;         // times the game opened a redirected path since the hook was installed
    std::string last_error;
};

class VfsApply {
public:
    static VfsApply& instance();
    // Recomputes the redirects for the running game and installs / replaces / removes the hook. Returns false with `err`
    // when something was refused or failed (the game is left without the hook then). No game running: ok, nothing to do.
    bool refresh(std::string& err);
    // Removes the hook (original bytes restored). Safe when nothing is applied.
    void unapply();
    // Called by the console watchdog when a new game process shows up / when the game is gone.
    bool on_game_started(pid_t pid);   // false = failed, call again (the loader may not be ready yet)
    void on_game_exited();
    VfsApplyStatus status();

private:
    VfsApply() = default;
    bool refresh_locked(std::string& err);
    void unapply_locked();
    pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    VfsApplyStatus st_;
};

// Redirects of enabled mods for a title (handlers/mods.cpp).
std::vector<vfshook::Entry> mods_vfs_entries(const std::string& title_id);

}  // namespace ps5mod
