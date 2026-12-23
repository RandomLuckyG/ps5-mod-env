#include "vfs_apply.hpp"

#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "safety.hpp"
#include "vfs_save.hpp"

namespace ps5mod {

VfsApply& VfsApply::instance() {
    static VfsApply inst;
    return inst;
}

static std::vector<vfshook::Entry> collect_entries(const std::string& title_id) {
    std::vector<vfshook::Entry> out = mods_vfs_entries(title_id);
    for (const auto& r : VfsSaveManager::instance().list_redirects()) {
        if (!r.enabled || r.title_id != title_id) continue;
        bool dup = false;
        for (const auto& e : out) if (e.from == r.original_path) dup = true;   // a mod entry wins over a manual one
        if (!dup) out.push_back({r.original_path, r.target_path});
    }
    return out;
}

void VfsApply::unapply_locked() {
    if (st_.active) {
        std::string ec, eh;
        if (MemEngine::instance().is_process_alive(st_.pid)) {
            if (!MemEngine::instance().remove_hook(st_.hook_id, ec, eh))
                LogHub::instance().push("vfs", "WARN", "could not remove the redirect hook: " + ec + " " + eh);
            else
                LogHub::instance().push("vfs", "INFO", "redirect hook removed (original bytes restored)");
        }
    }
    st_.active = false;
    st_.hook_id = 0;
    st_.redirects = 0;
}

void VfsApply::unapply() {
    MutexGuard g(&mu_);
    unapply_locked();
}

bool VfsApply::refresh_locked(std::string& err) {
    st_.enabled = SafetyGuard::instance().config().vfs_apply;
    st_.last_error.clear();
    ProcInfo game;
    if (!MemEngine::instance().get_active_game(game)) {
        unapply_locked();
        return true;
    }
    if (st_.active && st_.pid != game.pid) unapply_locked();   // another game process: the old hook is gone with it
    if (!st_.enabled) {
        unapply_locked();
        return true;
    }
    // Hits so far are counted per hook: remember nothing across a replace.
    unapply_locked();
    st_.pid = game.pid;
    st_.title_id = game.title_id;
    std::vector<vfshook::Entry> entries = collect_entries(game.title_id);
    if (entries.empty()) return true;
    if (entries.size() > vfshook::kMaxEntries) entries.resize(vfshook::kMaxEntries);
    std::string verr;
    if (!vfshook::validate(entries, verr)) {
        err = st_.last_error = verr;
        return false;
    }
    std::vector<uint8_t> image = vfshook::build_cave(entries);
    if (image.empty()) {
        err = st_.last_error = "could not build the detour";
        return false;
    }
    uint64_t open_addr = 0, cave = 0;
    std::string ec, eh;
    if (!MemEngine::instance().resolve_module_symbol(game.pid, "libkernel.sprx", "open", false, open_addr, eh)) {
        err = st_.last_error = "cannot find libkernel open: " + eh;
        return false;
    }
    {   // A hook left on `open` by an earlier daemon instance (hooks live in the game, not in the daemon): never stack on it.
        uint8_t head[14] = {0};
        std::string rerr;
        if (MemEngine::instance().read_mem(game.pid, open_addr, head, sizeof(head), rerr)) {
            const bool xo_jump = head[0] == 0x49 && head[1] == 0xBB && head[10] == 0x41 && head[11] == 0xFF && head[12] == 0xE3;
            const bool abs_jump = head[0] == 0xFF && head[1] == 0x25;
            if (xo_jump || abs_jump) {
                err = st_.last_error = "libkernel open already starts with a hook jump (left by an earlier daemon instance or another tool): close the game and start it again";
                return false;
            }
        }
    }
    if (!MemEngine::instance().alloc_private_trampoline(game.pid, 16384, cave, ec, eh)) {
        err = st_.last_error = "no cave: " + ec + " " + eh;
        return false;
    }
    std::string werr;
    if (!MemEngine::instance().write_mem_raw(game.pid, cave, image.data(), image.size(), werr)) {
        err = st_.last_error = "cannot write the detour: " + werr;
        std::string ferr;
        MemEngine::instance().free_private_region(game.pid, cave, 16384, ferr);
        return false;
    }
    HookEntry he;
    if (!MemEngine::instance().install_hook(game.pid, "vfs_redirect", open_addr, false, "detour", cave, 0.0, he, ec, eh, true)) {
        err = st_.last_error = "hook install refused: " + ec + " " + eh;
        std::string ferr;
        MemEngine::instance().free_private_region(game.pid, cave, 16384, ferr);
        return false;
    }
    // The slot is empty until now: the detour would jump to 0 if `open` ran in this instant (the hook is placed and the
    // slot written back to back; installing at the start of the game keeps this window harmless).
    uint64_t tramp = he.trampoline_addr;
    if (!MemEngine::instance().write_mem_raw(game.pid, cave + vfshook::kSlotOff, &tramp, sizeof(tramp), werr)) {
        std::string rec, reh;
        MemEngine::instance().remove_hook(he.id, rec, reh);
        err = st_.last_error = "cannot set the trampoline slot: " + werr + " (hook removed)";
        return false;
    }
    st_.active = true;
    st_.hook_id = he.id;
    st_.cave = cave;
    st_.redirects = entries.size();
    LogHub::instance().push("vfs", "INFO", "redirect hook installed for " + game.title_id + ": " + std::to_string(entries.size()) + " redirect(s)");
    return true;
}

bool VfsApply::refresh(std::string& err) {
    MutexGuard g(&mu_);
    return refresh_locked(err);
}

bool VfsApply::on_game_started(pid_t pid) {
    (void)pid;
    if (!SafetyGuard::instance().config().vfs_apply) return true;
    std::string err;
    if (!refresh(err)) {
        LogHub::instance().push("vfs", "WARN", "automatic apply failed (will retry): " + err);
        return false;
    }
    return true;
}

void VfsApply::on_game_exited() {
    MutexGuard g(&mu_);
    st_.active = false;   // the process (and its hook and cave) is gone
    st_.hook_id = 0;
    st_.redirects = 0;
}

VfsApplyStatus VfsApply::status() {
    MutexGuard g(&mu_);
    VfsApplyStatus s = st_;
    s.enabled = SafetyGuard::instance().config().vfs_apply;
    if (s.active) {
        uint64_t hits = 0;
        std::string e;
        if (MemEngine::instance().read_mem(s.pid, s.cave + vfshook::kCountOff, &hits, sizeof(hits), e)) s.hits = hits;
    }
    return s;
}

}  // namespace ps5mod
