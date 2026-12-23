// REST handlers: VFS & SAVE
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "vfs_apply.hpp"
#include "console_io.hpp"
#include "selftest.hpp"
#include "ftp_server.hpp"
#include "webui.hpp"
#include <signal.h>
#include <ps5/kernel.h>
#include <map>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <regex.h>

namespace ps5mod {

// Returns true when it answered the request (resp is filled in), false when the route is not one of its own.
static std::string vfs_status_json() {
    VfsApplyStatus s = VfsApply::instance().status();
    return "{\"enabled\":" + std::string(s.enabled ? "true" : "false") + ",\"active\":" + (s.active ? "true" : "false") +
           ",\"pid\":" + std::to_string(s.pid) + ",\"title_id\":" + json_str(s.title_id) +
           ",\"redirects\":" + std::to_string(s.redirects) + ",\"hits\":" + std::to_string(s.hits) +
           ",\"hook_id\":" + std::to_string(s.hook_id) + ",\"last_error\":" + json_str(s.last_error) +
           ",\"note\":\"off unless config.json has vfs_apply true; the hook must be installed before the game opens the file\"}";
}

bool handle_vfs_save(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "GET" && req.path == "/vfs/status") {
        resp.body = ok_resp(vfs_status_json());
        return true;
    }
    if (req.method == "POST" && req.path == "/vfs/apply") {
        if (!SafetyGuard::instance().config().vfs_apply) {
            resp.status = 403;
            resp.body = err_resp("E_VFS_DISABLED", "VFS redirects are off. Set \"vfs_apply\": true in /data/ps5_mod_env/config.json and restart the daemon.");
            return true;
        }
        std::string err;
        if (!VfsApply::instance().refresh(err)) {
            resp.status = 500;
            resp.body = err_resp("E_VFS_APPLY", err);
            return true;
        }
        resp.body = ok_resp(vfs_status_json());
        return true;
    }
    if (req.method == "POST" && req.path == "/vfs/unapply") {
        VfsApply::instance().unapply();
        resp.body = ok_resp(vfs_status_json());
        return true;
    }
    if (req.method == "POST" && req.path == "/vfs/add") {
        std::string ec, eh;
        uint64_t id = VfsSaveManager::instance().add_redirect(
            jbody.str("title_id", ""), jbody.str("orig_path", ""), jbody.str("target_path", ""), ec, eh);
        if (!id) {
            resp.status = (ec == "E_PATH_FORBIDDEN") ? 403 : 400;
            resp.body = err_resp(ec, eh);
            return true;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(id) + "}");
        if (SafetyGuard::instance().config().vfs_apply) { std::string rerr; VfsApply::instance().refresh(rerr); }
        return true;
    }
    if (req.method == "DELETE" && req.path == "/vfs/remove") {
        uint64_t id = req.params.count("id") ? strtoull(req.params.at("id").c_str(), nullptr, 10) : jbody.u64("id", 0);
        bool ok = VfsSaveManager::instance().remove_redirect(id);
        resp.body = ok ? ok_resp("{\"removed\":" + std::to_string(id) + "}") : err_resp("E_NOT_FOUND", "VFS ID not found");
        if (ok && SafetyGuard::instance().config().vfs_apply) { std::string rerr; VfsApply::instance().refresh(rerr); }
        return true;
    }
    if (req.method == "GET" && req.path == "/vfs/list") {
        auto list = VfsSaveManager::instance().list_redirects();
        std::string arr = "[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(list[i].id) + ",\"title_id\":" + json_str(list[i].title_id) +
                   ",\"orig_path\":" + json_str(list[i].original_path) + ",\"target_path\":" + json_str(list[i].target_path) + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"redirects\":" + arr + "}");
        return true;
    }

    if (req.method == "POST" && req.path == "/save/backup") {
        std::string dir, err;
        bool same = false;
        bool ok = VfsSaveManager::instance().backup_save(jbody.str("title_id", ""), dir, err, &same);
        resp.body = ok ? ok_resp("{\"backup_dir\":" + json_str(dir) + ",\"unchanged\":" + (same ? "true" : "false") + "}") : err_resp("E_SAVE_BACKUP", err);
        return true;
    }
    if (req.method == "POST" && req.path == "/save/restore") {
        std::string err;
        bool ok = VfsSaveManager::instance().restore_save(jbody.str("title_id", ""), jbody.str("snapshot", ""), err);
        resp.body = ok ? ok_resp("{\"restored\":true}") : err_resp("E_SAVE_RESTORE", err);
        return true;
    }
    if (req.method == "GET" && req.path == "/save/list") {
        std::string tid = req.params.count("title_id") ? req.params.at("title_id") : "";
        auto snaps = VfsSaveManager::instance().list_backups(tid);
        std::string arr = "[";
        for (size_t i = 0; i < snaps.size(); ++i) { if (i) arr += ","; arr += json_str(snaps[i]); }
        arr += "]";
        resp.body = ok_resp("{\"snapshots\":" + arr + "}");
        return true;
    }
    return false;
}

} // namespace ps5mod
