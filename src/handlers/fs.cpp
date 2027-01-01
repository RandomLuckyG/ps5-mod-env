// REST handlers: FILESYSTEM (/fs)
// Moved verbatim from NetServer::dispatch() (stage 3); only `return resp;` became `return true;`.
#include "handlers.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"
#include "selftest.hpp"
#include "ftp_server.hpp"
#include "webui.hpp"
#include "file_follow.hpp"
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
bool handle_fs(const HttpRequest& req, const JsonVal& jbody, HttpResponse& resp) {
    if (req.method == "POST" && req.path == "/fs/chmod") {
        std::string canon, perr;
        if (!SafetyGuard::instance().is_write_path_allowed(jbody.str("path", ""), canon, perr)) {
            resp.status = 403;
            resp.body = err_resp("E_PATH_FORBIDDEN", perr);
            return true;
        }
        mode_t mode = 0;
        if (!parse_octal_mode(jbody.str("mode", ""), mode)) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "mode: octal string such as \"755\" required");
            return true;
        }
        if (chmod(canon.c_str(), mode) != 0) {
            resp.status = (errno == ENOENT) ? 404 : 500;
            resp.body = err_resp(errno == ENOENT ? "E_FILE_NOT_FOUND" : "E_FS_CHMOD", std::string("chmod failed: ") + strerror(errno));
            return true;
        }
        resp.body = ok_resp("{\"path\":" + json_str(canon) + ",\"mode\":" + json_str(jbody.str("mode", "")) + "}");
        return true;
    }
    if (req.path == "/fs") {
        std::string raw_path = req.params.count("path") ? req.params.at("path") : "";
        if (raw_path.empty()) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "Query param ?path=... required");
            return true;
        }

        if (req.method == "GET") {
            std::string canon, perr;
            if (!SafetyGuard::instance().is_read_path_allowed(raw_path, canon, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return true;
            }
            struct stat st{};
            if (stat(canon.c_str(), &st) != 0) {
                resp.status = 404;
                resp.body = err_resp("E_FILE_NOT_FOUND", "Path not found: " + canon);
                return true;
            }
            if (S_ISDIR(st.st_mode)) {
                DIR* d = opendir(canon.c_str());
                if (!d) {
                    resp.status = 500;
                    resp.body = err_resp("E_FS_READ", "Failed to open directory");
                    return true;
                }
                std::string arr = "[";
                bool first = true;
                struct dirent* ent;
                while ((ent = readdir(d)) != nullptr) {
                    std::string n = ent->d_name;
                    if (n == "." || n == "..") continue;
                    struct stat cst{};
                    std::string full = (canon == "/" ? "" : canon) + "/" + n;
                    stat(full.c_str(), &cst);
                    if (!first) arr += ",";
                    first = false;
                    arr += "{\"name\":" + json_str(n) + ",\"is_dir\":" + (S_ISDIR(cst.st_mode) ? "true" : "false") +
                           ",\"size\":" + std::to_string(cst.st_size) + "}";
                }
                closedir(d);
                arr += "]";
                resp.body = ok_resp("{\"path\":" + json_str(canon) + ",\"entries\":" + arr + "}");
                return true;
            }

            // Part of a file: offset=<byte> [length=<bytes>], or tail=<lines>. X-File-Size and X-Next-Offset let a client
            // follow a growing log. At most 4 MB per answer, regular files only, any file size.
            if (req.params.count("offset") || req.params.count("tail")) {
                constexpr uint64_t kMaxPart = 4 * 1024 * 1024;
                uint64_t off = 0, len = kMaxPart, lines = 0;
                const bool by_tail = req.params.count("tail") > 0;
                if ((by_tail && req.params.count("offset")) ||
                    (by_tail && (!parse_dec(req.params.at("tail"), lines) || lines == 0 || lines > 100000)) ||
                    (!by_tail && !parse_dec(req.params.at("offset"), off)) ||
                    (req.params.count("length") && !parse_dec(req.params.at("length"), len))) {
                    resp.status = 400;
                    resp.body = err_resp("E_INVALID_ARG", "Use offset=<byte> with an optional length=<bytes>, or tail=<1..100000 lines>");
                    return true;
                }
                if (!S_ISREG(st.st_mode)) {
                    resp.status = 400;
                    resp.body = err_resp("E_INVALID_ARG", "offset and tail work on regular files only");
                    return true;
                }
                const uint64_t size = static_cast<uint64_t>(st.st_size);
                len = std::min(len, kMaxPart);
                if (by_tail) { len = std::min(size, kMaxPart); off = size - len; }
                std::string part;
                if (off < size && !read_at(canon, off, static_cast<size_t>(std::min(len, size - off)), part)) {
                    resp.status = 500;
                    resp.body = err_resp("E_FS_READ", "Failed to read file");
                    return true;
                }
                if (by_tail) {
                    const size_t skip = tail_start(part, static_cast<size_t>(lines));
                    part.erase(0, skip);
                    off += skip;
                }
                resp.content_type = "application/octet-stream";
                resp.extra_headers = "X-File-Size: " + std::to_string(size) + "\r\nX-Offset: " + std::to_string(off) +
                                     "\r\nX-Next-Offset: " + std::to_string(off + part.size()) + "\r\n";
                resp.body = std::move(part);
                return true;
            }

            if (!S_ISREG(st.st_mode)) {   // opening a device can block
                resp.status = 400;
                resp.body = err_resp("E_INVALID_ARG", "Not a regular file: " + canon);
                return true;
            }
            int fd = open(canon.c_str(), O_RDONLY);
            if (fd < 0) {
                resp.status = 500;
                resp.body = err_resp("E_FS_READ", "Failed to open file");
                return true;
            }
            if (st.st_size > 32 * 1024 * 1024) {
                close(fd);
                resp.status = 413;
                resp.body = err_resp("E_FILE_TOO_LARGE", "File exceeds 32 MB; download it over FTP :1337");
                return true;
            }
            std::string out;
            out.resize(static_cast<size_t>(st.st_size));
            size_t total = 0;
            while (total < out.size()) {
                ssize_t n = read(fd, &out[total], out.size() - total);
                if (n <= 0) break;
                total += static_cast<size_t>(n);
            }
            close(fd);
            out.resize(total);
            resp.content_type = "application/octet-stream";
            resp.body = std::move(out);
            return true;
        }

        if (req.method == "PUT") {
            std::string canon, perr;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_path, canon, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return true;
            }
            // Ensure parent directory exists
            size_t slash = canon.find_last_of('/');
            if (slash != std::string::npos && slash > 0) {
                std::string pdir = canon.substr(0, slash);
                std::string cur;
                for (size_t i = 0; i < pdir.size(); ++i) {
                    cur.push_back(pdir[i]);
                    if (pdir[i] == '/' && cur.size() > 1) mkdir(cur.c_str(), 0755);
                }
                mkdir(cur.c_str(), 0755);
            }
            // Write to a temp file and rename, so a failure never leaves a partial target
            static std::atomic<uint32_t> s_part_seq{0};
            const std::string tmp = canon + ".part" + std::to_string(s_part_seq.fetch_add(1));
            int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0) {
                resp.status = 500;
                resp.body = err_resp("E_FS_WRITE", std::string("open failed: ") + strerror(errno));
                return true;
            }
            size_t written = 0;
            while (written < req.body.size()) {
                ssize_t w = write(fd, req.body.data() + written, req.body.size() - written);
                if (w <= 0) break;
                written += static_cast<size_t>(w);
            }
            const bool synced = fsync(fd) == 0;
            const bool closed = close(fd) == 0;
            if (written != req.body.size() || !synced || !closed || rename(tmp.c_str(), canon.c_str()) != 0) {
                unlink(tmp.c_str());
                resp.status = 500;
                resp.body = err_resp("E_FS_WRITE", "Write failed; the existing file was left unchanged");
                return true;
            }
            resp.body = ok_resp("{\"path\":" + json_str(canon) + ",\"bytes_written\":" + std::to_string(written) + "}");
            return true;
        }

        if (req.method == "DELETE") {
            std::string canon, perr;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_path, canon, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return true;
            }
            if (unlink(canon.c_str()) != 0 && rmdir(canon.c_str()) != 0) {
                resp.status = 404;
                resp.body = err_resp("E_FS_DELETE", std::string("delete failed: ") + strerror(errno));
                return true;
            }
            resp.body = ok_resp("{\"deleted\":" + json_str(canon) + "}");
            return true;
        }

        if (req.method == "POST") {
            std::string dest_raw = req.params.count("dest") ? req.params.at("dest") : "";
            std::string canon_src, canon_dst, perr;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_path, canon_src, perr) ||
                !SafetyGuard::instance().is_write_path_allowed(dest_raw, canon_dst, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return true;
            }
            if (rename(canon_src.c_str(), canon_dst.c_str()) != 0) {
                resp.status = 500;
                resp.body = err_resp("E_FS_RENAME", std::string("rename failed: ") + strerror(errno));
                return true;
            }
            resp.body = ok_resp("{\"from\":" + json_str(canon_src) + ",\"to\":" + json_str(canon_dst) + "}");
            return true;
        }
    }
    return false;
}

} // namespace ps5mod
