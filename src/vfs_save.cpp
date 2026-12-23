#include "vfs_save.hpp"
#include <vector>
#include "backup_dedup.hpp"
#include "backup_policy.hpp"
#include <ctype.h>
#include "safety.hpp"
#include "log_hub.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

namespace ps5mod {

VfsSaveManager& VfsSaveManager::instance() {
    static VfsSaveManager inst;
    return inst;
}

static void mkpath(const std::string& path) {
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' && cur.size() > 1) mkdir(cur.c_str(), 0755);
    }
    if (!cur.empty()) mkdir(cur.c_str(), 0755);
}

// Files that could not be copied during the current backup/restore (disk full, I/O error) on this thread
static thread_local size_t g_copy_failures = 0;

static bool copy_file_simple(const std::string& src, const std::string& dst) {
    int in_fd = open(src.c_str(), O_RDONLY);
    if (in_fd < 0) return false;
    int out_fd = open(dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return false;
    }
    std::vector<char> bufv(32768);   // heap: a client thread's stack is small
    char* const buf = bufv.data();
    ssize_t n;
    bool ok = true;
    while ((n = read(in_fd, buf, bufv.size())) > 0) {
        if (write(out_fd, buf, static_cast<size_t>(n)) != n) {
            ok = false;
            break;
        }
    }
    close(out_fd);
    close(in_fd);
    return ok;
}

bool VfsSaveManager::copy_dir_recursive(const std::string& src, const std::string& dst, size_t& files_copied) {
    DIR* d = opendir(src.c_str());
    if (!d) return false;
    mkpath(dst);
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string sp = src + "/" + name;
        std::string dp = dst + "/" + name;
        struct stat st{};
        if (stat(sp.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            copy_dir_recursive(sp, dp, files_copied);
        } else if (S_ISREG(st.st_mode)) {
            if (copy_file_simple(sp, dp)) ++files_copied; else ++g_copy_failures;
        }
    }
    closedir(d);
    return true;
}

uint64_t VfsSaveManager::add_redirect(const std::string& title_id, const std::string& orig_path,
                                      const std::string& target_path,
                                      std::string& err_code, std::string& err_hint) {
    std::string canon_target, reason;
    if (!SafetyGuard::instance().is_write_path_allowed(target_path, canon_target, reason)) {
        err_code = "E_PATH_FORBIDDEN";
        err_hint = "VFS target must reside in /data/ or /mnt/usb0/: " + reason;
        return 0;
    }
    std::string canon_orig;
    if (!SafetyGuard::instance().canonicalize_path(orig_path, canon_orig)) {
        err_code = "E_INVALID_PATH";
        err_hint = "Invalid original path";
        return 0;
    }
    MutexGuard g(&mu_);
    VfsRedirect r;
    r.id = next_id_++;
    r.title_id = title_id;
    r.original_path = canon_orig;
    r.target_path = canon_target;
    r.enabled = true;
    redirects_.push_back(std::move(r));
    LogHub::instance().push("daemon", "INFO", "VFS redirect #" + std::to_string(redirects_.back().id) +
                            ": " + canon_orig + " -> " + canon_target);
    return redirects_.back().id;
}

bool VfsSaveManager::remove_redirect(uint64_t id) {
    MutexGuard g(&mu_);
    for (auto it = redirects_.begin(); it != redirects_.end(); ++it) {
        if (it->id == id) {
            redirects_.erase(it);
            return true;
        }
    }
    return false;
}

void VfsSaveManager::clear_redirects(const std::string& title_id) {
    MutexGuard g(&mu_);
    if (title_id.empty()) {
        redirects_.clear();
        return;
    }
    redirects_.erase(std::remove_if(redirects_.begin(), redirects_.end(),
                     [&](const VfsRedirect& r) { return r.title_id == title_id; }),
                     redirects_.end());
}

std::vector<VfsRedirect> VfsSaveManager::list_redirects() const {
    MutexGuard g(&mu_);
    return redirects_;
}

std::string VfsSaveManager::resolve_redirect(const std::string& title_id, const std::string& path) const {
    MutexGuard g(&mu_);
    for (const auto& r : redirects_) {
        if (!r.enabled) continue;
        if (!r.title_id.empty() && r.title_id != title_id) continue;
        if (r.original_path == path) return r.target_path;
    }
    // Convention fallback: /data/mods/<TitleID>/<rel_path>
    if (!title_id.empty() && !path.empty() && path[0] == '/') {
        std::string mod_path = "/data/mods/" + title_id + path;
        struct stat st{};
        if (stat(mod_path.c_str(), &st) == 0) return mod_path;
    }
    return path;
}

// Title IDs and snapshot names become path components: nothing that can leave the folder
static bool is_plain_name(const std::string& n) {
    if (n.empty() || n.size() > 64 || n == "." || n == "..") return false;
    for (char c : n) {
        if (!isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') return false;
    }
    return true;
}

// Signature of every regular file below `root` (relative path -> size + content hash), for backup de-duplication.
static bool tree_signature(const std::string& root, const std::string& rel, TreeSig& out) {
    DIR* d = opendir((rel.empty() ? root : root + "/" + rel).c_str());
    if (!d) return false;
    bool ok = true;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string r = rel.empty() ? name : rel + "/" + name;
        std::string full = root + "/" + r;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) { ok = false; continue; }
        if (S_ISDIR(st.st_mode)) {
            if (!tree_signature(root, r, out)) ok = false;
        } else if (S_ISREG(st.st_mode)) {
            int fd = open(full.c_str(), O_RDONLY);
            if (fd < 0) { ok = false; continue; }
            std::vector<char> buf(32768);   // heap: small thread stacks
            Fnv1a64 h;
            uint64_t total = 0;
            ssize_t n;
            while ((n = read(fd, buf.data(), buf.size())) > 0) {
                h.update(buf.data(), static_cast<size_t>(n));
                total += static_cast<uint64_t>(n);
            }
            if (n < 0) ok = false;
            close(fd);
            out[r] = FileSig{total, h.value()};
        }
    }
    closedir(d);
    return ok;
}

// Removes a folder tree that THIS backup call just created (never used on older backups).
static void remove_tree(const std::string& path) {
    DIR* d = opendir(path.c_str());
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != nullptr) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string full = path + "/" + name;
            struct stat st{};
            if (lstat(full.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) remove_tree(full); else unlink(full.c_str());
        }
        closedir(d);
    }
    rmdir(path.c_str());
}

static std::string g_backup_root = "/data/ps5_mod_env/backups";
void VfsSaveManager::set_backup_root(const std::string& root) { g_backup_root = effective_backup_root(root); }

bool VfsSaveManager::backup_save(const std::string& title_id, std::string& backup_dir_out, std::string& err,
                                 bool* unchanged) {
    if (unchanged) *unchanged = false;
    if (title_id.empty()) {
        err = "Empty Title ID";
        return false;
    }
    if (!is_plain_name(title_id)) {
        err = "Invalid Title ID";
        return false;
    }
    char ts_buf[32];
    snprintf(ts_buf, sizeof(ts_buf), "%llu", static_cast<unsigned long long>(unix_ms()));
    std::string dst_root = g_backup_root + "/" + title_id + "/" + ts_buf;
    mkpath(dst_root);
    backup_dir_out = dst_root;
    g_copy_failures = 0;

    // Scan /user/home/<uid>/savedata/<TitleID>
    DIR* home = opendir("/user/home");
    if (!home) {
        err = "Could not open /user/home";
        return false;
    }
    size_t total_files = 0;
    struct dirent* uent;
    while ((uent = readdir(home)) != nullptr) {
        std::string uid = uent->d_name;
        if (uid == "." || uid == "..") continue;
        // PS4 titles save under savedata/, PS5 titles under savedata_prospero/ ("<uid>@prospero" in the snapshot)
        static const char* kKinds[2][2] = {{"savedata", ""}, {"savedata_prospero", "@prospero"}};
        for (auto& kind : kKinds) {
            std::string src = "/user/home/" + uid + "/" + kind[0] + "/" + title_id;
            struct stat st{};
            if (stat(src.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                copy_dir_recursive(src, dst_root + "/" + uid + kind[1], total_files);
            }
        }
    }
    closedir(home);

    if (g_copy_failures > 0) {
        err = std::to_string(g_copy_failures) + " save file(s) could not be copied (disk full or I/O error); " +
              std::to_string(total_files) + " were copied";
        return false;
    }
    if (total_files == 0) {
        err = std::string(kNoSaveFilesMsg) + " under /user/home/*/savedata{,_prospero}/" + title_id;
        return false;
    }

    // Identical to the newest earlier backup? Then keep that one and drop the copy made just now.
    std::string title_root = g_backup_root + "/" + title_id;
    std::vector<std::string> names;
    if (DIR* td = opendir(title_root.c_str())) {
        struct dirent* te;
        while ((te = readdir(td)) != nullptr) names.push_back(te->d_name);
        closedir(td);
    }
    std::string prev = newest_before(names, ts_buf);
    if (!prev.empty()) {
        TreeSig a, b;
        if (tree_signature(dst_root, "", a) && tree_signature(title_root + "/" + prev, "", b) &&
            trees_identical(a, b)) {
            remove_tree(dst_root);
            backup_dir_out = title_root + "/" + prev;
            if (unchanged) *unchanged = true;
            LogHub::instance().push("daemon", "INFO", "save backup " + title_id + ": unchanged since " + prev +
                                    ", no new copy kept");
        }
    }
    return true;
}

bool VfsSaveManager::restore_save(const std::string& title_id, const std::string& snapshot_name, std::string& err) {
    if (title_id.empty() || snapshot_name.empty()) {
        err = "Title ID and snapshot name required";
        return false;
    }
    if (!is_plain_name(title_id) || !is_plain_name(snapshot_name)) {
        err = "Invalid Title ID or snapshot name";
        return false;
    }
    std::string src_root = "/data/ps5_mod_env/backups/" + title_id + "/" + snapshot_name;
    DIR* d = opendir(src_root.c_str());
    if (!d) {
        err = "Backup snapshot not found: " + src_root;
        return false;
    }
    size_t total_files = 0;
    struct dirent* uent;
    while ((uent = readdir(d)) != nullptr) {
        std::string uid = uent->d_name;
        if (uid == "." || uid == "..") continue;
        std::string src = src_root + "/" + uid;
        std::string kind = "savedata";
        size_t at = uid.find('@');
        if (at != std::string::npos) {
            if (uid.substr(at) != "@prospero") continue;
            kind = "savedata_prospero";
            uid = uid.substr(0, at);
        }
        if (!is_plain_name(uid)) continue;
        std::string dst = "/user/home/" + uid + "/" + kind + "/" + title_id;
        copy_dir_recursive(src, dst, total_files);
    }
    closedir(d);
    if (total_files == 0) {
        err = "Snapshot contained no files to restore";
        return false;
    }
    LogHub::instance().push("daemon", "INFO", "Restored " + std::to_string(total_files) +
                            " save files for " + title_id + " from " + snapshot_name);
    return true;
}

std::vector<std::string> VfsSaveManager::list_backups(const std::string& title_id) const {
    std::vector<std::string> out;
    if (!title_id.empty() && !is_plain_name(title_id)) return out;
    std::string root = "/data/ps5_mod_env/backups/" + title_id;
    DIR* d = opendir(root.c_str());
    if (!d) return out;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        out.push_back(name);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace ps5mod
