// REST handlers: MOD PACKAGES (stage 6). Logic lives in mod_package.hpp (PC-tested with fault injection);
// this file only supplies the real file system and the HTTP mapping. Verified on a console (enable/disable, pre-existing file restore, interrupted-install recovery).
#include "handlers.hpp"
#include "mod_package.hpp"
#include "log_hub.hpp"
#include "safety.hpp"
#include "vfs_apply.hpp"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>
#include <atomic>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

namespace ps5mod {
namespace {

constexpr size_t kMaxTextFile = 1u << 20;

void mkdirs(const std::string& path) {
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' && cur.size() > 1) mkdir(cur.c_str(), 0755);
    }
    if (!cur.empty()) mkdir(cur.c_str(), 0755);
}

std::string parent_of(const std::string& p) {
    size_t s = p.rfind('/');
    return s == std::string::npos || s == 0 ? "/" : p.substr(0, s);
}

// Copies src to dst through "<dst>.part.<token>" (same naming as FTP uploads, so stale ones are cleaned the same way)
// and renames over dst: dst is either the old file or the complete new one.
bool copy_atomic(const std::string& src, const std::string& dst, std::string& err) {
    static std::atomic<uint32_t> counter{1};
    int in = open(src.c_str(), O_RDONLY);
    if (in < 0) { err = std::string("open source: ") + strerror(errno); return false; }
    mkdirs(parent_of(dst));
    char token[24];
    snprintf(token, sizeof(token), "%08x%08x", static_cast<unsigned>(time(nullptr)), counter.fetch_add(1));
    std::string part = dst + ".part." + token;
    int out = open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) { err = std::string("create temp file: ") + strerror(errno); close(in); return false; }
    std::vector<char> buf(1 << 20);
    bool ok = true;
    while (ok) {
        ssize_t n = read(in, buf.data(), buf.size());
        if (n < 0) { err = std::string("read: ") + strerror(errno); ok = false; break; }
        if (n == 0) break;
        for (ssize_t off = 0; off < n;) {
            ssize_t w = write(out, buf.data() + off, static_cast<size_t>(n - off));
            if (w <= 0) { err = std::string("write: ") + strerror(errno); ok = false; break; }
            off += w;
        }
    }
    if (ok && fsync(out) != 0) { err = std::string("fsync: ") + strerror(errno); ok = false; }
    close(in);
    if (close(out) != 0 && ok) { err = std::string("close: ") + strerror(errno); ok = false; }
    if (ok && rename(part.c_str(), dst.c_str()) != 0) { err = std::string("rename: ") + strerror(errno); ok = false; }
    if (!ok) unlink(part.c_str());
    return ok;
}

modpkg::FsOps posix_fs() {
    modpkg::FsOps o;
    o.exists = [](const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; };
    o.read_text = [](const std::string& p, std::string& out) {
        int fd = open(p.c_str(), O_RDONLY);
        if (fd < 0) return false;
        out.clear();
        char buf[4096];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            out.append(buf, static_cast<size_t>(n));
            if (out.size() > kMaxTextFile) { close(fd); return false; }
        }
        close(fd);
        return n == 0;
    };
    o.write_text = [](const std::string& p, const std::string& text) {
        mkdirs(parent_of(p));
        std::string part = p + ".part.0000000000000000";
        int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return false;
        bool ok = true;
        for (size_t off = 0; off < text.size() && ok;) {
            ssize_t w = write(fd, text.data() + off, text.size() - off);
            if (w <= 0) ok = false; else off += static_cast<size_t>(w);
        }
        if (ok && fsync(fd) != 0) ok = false;
        if (close(fd) != 0) ok = false;
        if (ok && rename(part.c_str(), p.c_str()) != 0) ok = false;
        if (!ok) unlink(part.c_str());
        return ok;
    };
    o.copy = copy_atomic;
    o.canon = resolve_real_path;
    o.remove = [](const std::string& p) { return unlink(p.c_str()) == 0 || errno == ENOENT; };
    o.list = [](const std::string& dir, std::vector<std::string>& names) {
        names.clear();
        DIR* d = opendir(dir.c_str());
        if (!d) return false;
        while (struct dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n != "." && n != "..") names.push_back(n);
        }
        closedir(d);
        return true;
    };
    return o;
}

pthread_mutex_t g_mods_mu = PTHREAD_MUTEX_INITIALIZER;  // one mod operation at a time (journal files are shared)

modpkg::ModManager& manager() {
    static modpkg::ModManager mm(posix_fs());
    return mm;
}

std::string strings_json(const std::vector<std::string>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + json_str(v[i]);
    return s + "]";
}

void answer(const modpkg::Result& r, HttpResponse& resp) {
    std::string data = "{\"details\":" + strings_json(r.details) + "}";
    if (r.ok) {
        resp.body = make_response(true, "E_OK", data, r.message);
        return;
    }
    const std::string& c = r.code;
    resp.status = c == "E_MOD_INVALID" ? 400 : (c == "E_MOD_CONFLICT" || c == "E_MOD_ENABLED" || c == "E_MOD_DEPENDENTS" || c == "E_MOD_DEPENDENCY" ||
                                                 c == "E_MOD_VERSION" || c == "E_MOD_INTERRUPTED" || c == "E_MOD_NOT_ENABLED") ? 409 : 500;
    resp.body = err_resp(c, r.message, data);
}

modpkg::InstallOptions options_from(const JsonVal& body) {
    modpkg::InstallOptions o;
    o.app_ver = body.str("app_ver", "");
    o.force = body.boolean("force", false);
    return o;
}

}  // namespace

// Called once at start: finishes or undoes any install/rollback that a crash interrupted.
void mods_recover_at_start() {
    MutexGuard g(&g_mods_mu);
    modpkg::Result r = manager().recover();
    if (!r.details.empty() || !r.ok) LogHub::instance().push("mods", "INFO", std::string("recover: ") + r.message);
}

// Set while handling enable / disable / recover; the redirects are recomputed after the mods lock is released.
static thread_local bool t_vfs_refresh = false;

std::vector<vfshook::Entry> mods_vfs_entries(const std::string& title_id) {
    MutexGuard g(&g_mods_mu);
    std::vector<vfshook::Entry> out;
    for (const auto& p : modpkg::enabled_vfs_for_title(manager().all_journals(), title_id)) out.push_back({p.first, p.second});
    return out;
}

static bool handle_mods_locked(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp);

bool handle_mods(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.path.compare(0, 6, "/mods/") != 0) return false;
    t_vfs_refresh = false;
    bool handled;
    {
        MutexGuard g(&g_mods_mu);
        handled = handle_mods_locked(req, jbody, resp);
    }
    if (t_vfs_refresh) {
        t_vfs_refresh = false;
        std::string err;
        if (!VfsApply::instance().refresh(err)) LogHub::instance().push("vfs", "WARN", "redirects not applied: " + err);
    }
    return handled;
}

static bool handle_mods_locked(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/mods/list") {
        std::vector<std::string> names;
        posix_fs().list("/data/mods", names);
        // A package is a folder; a plugin file that somebody put next to them is not a broken package
        names.erase(std::remove_if(names.begin(), names.end(), [](const std::string& n) {
            struct stat st{};
            return stat(("/data/mods/" + n).c_str(), &st) == 0 && !S_ISDIR(st.st_mode);
        }), names.end());
        std::string arr = "[";
        bool first = true;
        for (const auto& n : names) {
            if (!modpkg::valid_id(n)) continue;
            modpkg::Manifest m;
            std::vector<std::string> errs;
            bool valid = manager().load_manifest(n, m, errs);
            modpkg::Journal j;
            bool has_j = manager().load_journal(n, j);
            if (!first) arr += ",";
            first = false;
            arr += "{\"id\":" + json_str(n) + ",\"name\":" + json_str(valid ? m.name : n) + ",\"version\":" + json_str(valid ? m.version : "") +
                   ",\"valid\":" + (valid ? "true" : "false") + ",\"errors\":" + strings_json(errs) +
                   ",\"state\":" + json_str(has_j ? j.state : "not_installed") +
                   ",\"title_ids\":" + strings_json(valid ? m.title_ids : std::vector<std::string>()) +
                   ",\"plugin\":" + json_str(valid ? m.plugin : "") + "}";
        }
        resp.body = ok_resp("{\"mods\":" + arr + "]}");
        return true;
    }
    if (req.method == "GET" && req.path == "/mods/journal") {
        std::string id = req.params.count("id") ? req.params.at("id") : "";
        modpkg::Journal j;
        if (!manager().load_journal(id, j)) {
            resp.status = 404;
            resp.body = err_resp("E_MOD_NOT_ENABLED", "no journal for this mod");
            return true;
        }
        resp.body = ok_resp(modpkg::journal_to_json(j));
        return true;
    }
    if (req.method == "POST" && req.path == "/mods/validate") {
        answer(manager().validate(jbody.str("id", ""), options_from(jbody)), resp);
        return true;
    }
    if (req.method == "POST" && req.path == "/mods/enable") {
        modpkg::Result r = manager().install(jbody.str("id", ""), options_from(jbody));
        t_vfs_refresh = true;
        LogHub::instance().push("mods", "INFO", "enable " + jbody.str("id", "") + ": " + r.code);
        answer(r, resp);
        return true;
    }
    if (req.method == "POST" && req.path == "/mods/disable") {
        modpkg::Result r = manager().disable(jbody.str("id", ""), jbody.boolean("force", false));
        t_vfs_refresh = true;
        LogHub::instance().push("mods", "INFO", "disable " + jbody.str("id", "") + ": " + r.code);
        answer(r, resp);
        return true;
    }
    if (req.method == "POST" && req.path == "/mods/recover") {
        t_vfs_refresh = true;
        answer(manager().recover(), resp);
        return true;
    }
    return false;
}

}  // namespace ps5mod
