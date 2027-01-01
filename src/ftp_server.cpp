#include "ftp_server.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "ftp_transfer.hpp"
#include <vector>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <strings.h>

namespace ps5mod {

// ---- atomic upload plumbing (policy lives in ftp_transfer.hpp) ----
static ftpx::FileOps posix_file_ops() {
    ftpx::FileOps o;
    o.create_excl = [](const std::string& p) { return open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644); };
    o.write = [](int fd, const void* b, size_t n) -> long { return static_cast<long>(write(fd, b, n)); };
    o.sync = [](int fd) { return fsync(fd); };
    o.close = [](int fd) { return close(fd); };
    o.rename = [](const std::string& a, const std::string& b) { return rename(a.c_str(), b.c_str()); };
    o.unlink = [](const std::string& p) { return unlink(p.c_str()); };
    o.free_space = [](const std::string& path, uint64_t& out) {
        size_t sl = path.find_last_of('/');
        std::string dir = (sl == std::string::npos || sl == 0) ? "/" : path.substr(0, sl);
        struct statvfs sv{};
        if (statvfs(dir.c_str(), &sv) != 0) return false;
        out = static_cast<uint64_t>(sv.f_bavail) * static_cast<uint64_t>(sv.f_frsize);
        return true;
    };
    return o;
}

static std::string unique_part_token() {
    static std::atomic<uint32_t> counter{0};
    char buf[24];
    uint32_t a = static_cast<uint32_t>(monotonic_ms()) ^ (static_cast<uint32_t>(getpid()) << 16);
    snprintf(buf, sizeof(buf), "%08x%08x", a, counter.fetch_add(1) * 2654435761u);
    return buf;
}

// Removes leftover "<name>.part.<token>" files older than max_age_s in one directory (never recurses).
static void cleanup_stale_parts(const std::string& dir, time_t max_age_s) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    const time_t now = time(nullptr);
    while (struct dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (!ftpx::is_part_name(name)) continue;
        std::string full = dir + "/" + name;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (now - st.st_mtime >= max_age_s && unlink(full.c_str()) == 0) {
            LogHub::instance().push("ftp", "INFO", "Removed stale partial upload " + full);
        }
    }
    closedir(d);
}

static void cleanup_stale_parts_startup() {
    static const char* kDirs[] = {"/data/ps5_mod_env", "/data/user/patches/xml_prospero",
                                  "/data/user/patches/xml_orbis", "/data/mods"};
    for (const char* d : kDirs) cleanup_stale_parts(d, 3600);
}

static uint64_t xfer_now_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

int FtpServer::xfer_begin(const std::string& path, bool upload, uint64_t total) {
    pthread_mutex_lock(&xfer_mu_);
    int slot = -1;
    for (int i = 0; i < kXferSlots; i++) if (!xfer_[i].active) { slot = i; break; }
    if (slot >= 0) {
        Xfer& x = xfer_[slot];
        x = Xfer{};
        x.active = true; x.upload = upload; x.path = path; x.total = total;
        x.start_ms = xfer_now_ms();
    }
    pthread_mutex_unlock(&xfer_mu_);
    return slot;
}

void FtpServer::xfer_update(int slot, uint64_t bytes) {
    if (slot < 0) return;
    pthread_mutex_lock(&xfer_mu_);
    xfer_[slot].bytes = bytes;
    pthread_mutex_unlock(&xfer_mu_);
}

void FtpServer::xfer_end(int slot, bool ok) {
    if (slot < 0) return;
    pthread_mutex_lock(&xfer_mu_);
    Xfer& x = xfer_[slot];
    x.active = false; x.ok = ok; x.end_ms = xfer_now_ms();
    last_done_ = x;
    pthread_mutex_unlock(&xfer_mu_);
}

static std::string xfer_json(const std::string& path, bool upload, uint64_t total, uint64_t bytes,
                             uint64_t start_ms, uint64_t end_ms, bool active, bool ok) {
    uint64_t now = active ? xfer_now_ms() : end_ms;
    uint64_t el = now > start_ms ? now - start_ms : 1;
    double rate = static_cast<double>(bytes) * 1000.0 / static_cast<double>(el);
    char b[384];
    int pct = total ? static_cast<int>(bytes * 100 / total) : -1;
    long eta = (total && rate > 1 && total > bytes) ? static_cast<long>((total - bytes) / rate) : -1;
    snprintf(b, sizeof(b),
             ",\"dir\":\"%s\",\"bytes\":%llu,\"total\":%llu,\"percent\":%d,"
             "\"elapsed_ms\":%llu,\"rate_mb_s\":%.2f,\"eta_s\":%ld,\"active\":%s,\"ok\":%s}",
             upload ? "upload" : "download",
             static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(total), pct,
             static_cast<unsigned long long>(el), rate / 1048576.0, eta,
             active ? "true" : "false", ok ? "true" : "false");
    return "{\"path\":" + json_str(path) + b;
}

std::string FtpServer::progress_json() {
    std::string out = "{\"active\":[";
    bool first = true;
    pthread_mutex_lock(&xfer_mu_);
    for (int i = 0; i < kXferSlots; i++) {
        const Xfer& x = xfer_[i];
        if (!x.active) continue;
        if (!first) out += ",";
        first = false;
        out += xfer_json(x.path, x.upload, x.total, x.bytes, x.start_ms, x.end_ms, true, false);
    }
    out += "],\"last\":";
    if (last_done_.start_ms)
        out += xfer_json(last_done_.path, last_done_.upload, last_done_.total, last_done_.bytes,
                         last_done_.start_ms, last_done_.end_ms, false, last_done_.ok);
    else out += "null";
    pthread_mutex_unlock(&xfer_mu_);
    return out + "}";
}


struct FtpClientArg {
    FtpServer* srv;
    int fd;
};

FtpServer& FtpServer::instance() {
    static FtpServer inst;
    return inst;
}

bool FtpServer::acquire_slot() {
    MutexGuard g(&slot_mu_);
    if (active_clients_.load() >= kMaxClients) return false;
    active_clients_.fetch_add(1);
    return true;
}

void FtpServer::release_slot() {
    MutexGuard g(&slot_mu_);
    active_clients_.fetch_sub(1);
}

int FtpServer::bind_port(uint16_t preferred, uint16_t& bound_out) {
    uint16_t candidates[] = {preferred, 2121, 2122, 2123, 2124, 2125};
    for (uint16_t p : candidates) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) return -1;
        int yes = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(p);
        if (bind(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 &&
            listen(s, 8) == 0) {
            bound_out = p;
            return s;
        }
        close(s);
    }
    return -1;
}

bool FtpServer::start(uint16_t preferred_port) {
    if (running_.exchange(true)) return true;
    listen_fd_ = bind_port(preferred_port, port_);
    if (listen_fd_ < 0) {
        running_.store(false);
        return false;
    }
    create_thread(&accept_tid_, accept_thread_fn, this, kBackgroundStackBytes);
    LogHub::instance().push("daemon", "INFO", "Built-in FTP server listening on :" + std::to_string(port_));
    return true;
}

void FtpServer::stop() {
    if (!running_.exchange(false)) return;
    if (listen_fd_ >= 0) {
        shutdown(listen_fd_, SHUT_RDWR);
        close(listen_fd_);
        listen_fd_ = -1;
    }
    pthread_join(accept_tid_, nullptr);
}

void* FtpServer::accept_thread_fn(void* arg) {
    static_cast<FtpServer*>(arg)->accept_loop();
    return nullptr;
}

void* FtpServer::client_thread_fn(void* arg) {
    auto* ca = static_cast<FtpClientArg*>(arg);
    FtpServer* srv = ca->srv;
    int fd = ca->fd;
    delete ca;
    srv->handle_client(fd);
    close(fd);
    srv->release_slot();
    return nullptr;
}

void FtpServer::accept_loop() {
    while (running_.load()) {
        struct sockaddr_in cli{};
        socklen_t clilen = sizeof(cli);
        int cfd = accept(listen_fd_, reinterpret_cast<struct sockaddr*>(&cli), &clilen);
        if (cfd < 0) {
            if (!running_.load()) break;
            usleep(10000);
            continue;
        }
        if (!acquire_slot()) {
            const char* busy = "421 Too many connections\r\n";
            send(cfd, busy, strlen(busy), 0);
            close(cfd);
            continue;
        }
        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, kClientStackBytes);   // explicit: do not depend on the platform default
        auto* ca = new FtpClientArg{this, cfd};
        if (pthread_create(&tid, &attr, client_thread_fn, ca) != 0) {
            delete ca;
            close(cfd);
            release_slot();
        }
        pthread_attr_destroy(&attr);
    }
}

static bool ftp_send(int fd, const std::string& msg) {
    size_t sent = 0;
    while (sent < msg.size()) {
        ssize_t n = send(fd, msg.data() + sent, msg.size() - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

static std::string resolve_ftp_path(const std::string& cwd, const std::string& arg) {
    if (arg.empty()) return cwd;
    std::string combined = (arg[0] == '/') ? arg : (cwd == "/" ? ("/" + arg) : (cwd + "/" + arg));
    std::string canon;
    if (!SafetyGuard::instance().canonicalize_path(combined, canon)) return "/";
    return canon;
}

void FtpServer::handle_client(int ctrl_fd) {
    static std::atomic<bool> startup_cleaned{false};
    if (!startup_cleaned.exchange(true)) cleanup_stale_parts_startup();  // first connection after (re)start
    struct timeval tv{30, 0};
    setsockopt(ctrl_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(ctrl_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    ftp_send(ctrl_fd, "220 ps5_mod_env FTP Server ready (password = PIN, write-whitelisted to /data & /mnt/usb0)\r\n");

    const std::string peer = peer_address(ctrl_fd);
    std::string cwd = "/";
    std::string rnfr_path;
    off_t rest_offset = 0;
    uint64_t alloc_hint = 0;
    int pasv_listen_fd = -1;

    auto close_pasv = [&]() {
        if (pasv_listen_fd >= 0) { close(pasv_listen_fd); pasv_listen_fd = -1; }
    };

    auto accept_data = [&]() -> int {
        if (pasv_listen_fd < 0) return -1;
        struct timeval dtv{10, 0};
        setsockopt(pasv_listen_fd, SOL_SOCKET, SO_RCVTIMEO, &dtv, sizeof(dtv));
        int dfd = -1;
        for (int tries = 0; tries < 8 && dfd < 0; ++tries) {
            struct sockaddr_in cli{};
            socklen_t clilen = sizeof(cli);
            dfd = accept(pasv_listen_fd, reinterpret_cast<struct sockaddr*>(&cli), &clilen);
            if (dfd < 0) break;
            if (peer_address(dfd) != peer) { close(dfd); dfd = -1; }   // only the client that logged in gets the data
        }
        close_pasv();
        if (dfd >= 0) {
            setsockopt(dfd, SOL_SOCKET, SO_RCVTIMEO, &dtv, sizeof(dtv));
            setsockopt(dfd, SOL_SOCKET, SO_SNDTIMEO, &dtv, sizeof(dtv));
        }
        return dfd;
    };

    auto read_cmd = [&](std::string& line) -> bool {
        line.clear();
        char c;
        while (line.size() < 1024) {
            ssize_t n = recv(ctrl_fd, &c, 1, 0);
            if (n <= 0) return false;
            if (c == '\n') return true;
            if (c != '\r') line.push_back(c);
        }
        return false;
    };

    std::string line;
    bool authed = false;
    while (read_cmd(line)) {
        size_t sp = line.find(' ');
        std::string cmd = (sp == std::string::npos) ? line : line.substr(0, sp);
        std::string arg = (sp == std::string::npos) ? "" : line.substr(sp + 1);
        for (char& ch : cmd) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));

        // A browser can POST to this port; drop HTTP before any body line is read as a command
        if (cmd == "GET" || cmd == "POST" || cmd == "PUT" || cmd == "HEAD" || cmd == "OPTIONS") break;

        if (cmd == "USER") {
            ftp_send(ctrl_fd, "331 Password required (PIN)\r\n");
        } else if (cmd == "PASS") {
            // "PASS r:<nonce>:<mac>" = challenge login (nonce from "SITE CHALLENGE", signed over method FTP, path /);
            // anything else is the PIN.
            if (arg.compare(0, 2, "r:") == 0)
                authed = SafetyGuard::instance().check_challenge_response(arg.substr(2), "FTP", "/", peer_address(ctrl_fd));
            else
                authed = SafetyGuard::instance().check_api_key(arg, peer_address(ctrl_fd), true);
            if (!authed) {
                ftp_send(ctrl_fd, "530 Wrong PIN\r\n");
                break;
            }
            ftp_send(ctrl_fd, "230 Logged in\r\n");
        } else if (cmd == "QUIT") {
            ftp_send(ctrl_fd, "221 Goodbye\r\n");
            break;
        } else if (cmd == "SITE" && (arg == "CHALLENGE" || arg == "challenge") && !authed) {
            std::string nonce = SafetyGuard::instance().issue_challenge();
            if (nonce.empty()) ftp_send(ctrl_fd, "421 No challenge available\r\n");
            else ftp_send(ctrl_fd, "200 " + nonce + "\r\n");
        } else if (!authed && cmd != "SYST" && cmd != "FEAT" && cmd != "NOOP" && cmd != "OPTS") {
            ftp_send(ctrl_fd, "530 Login required\r\n");
        } else if (cmd == "SYST") {
            ftp_send(ctrl_fd, "215 UNIX Type: L8\r\n");
        } else if (cmd == "FEAT") {
            ftp_send(ctrl_fd, "211-Features:\r\n SIZE\r\n REST STREAM\r\n PASV\r\n UTF8\r\n211 End\r\n");
        } else if (cmd == "OPTS" || cmd == "NOOP") {
            ftp_send(ctrl_fd, "200 OK\r\n");
        } else if (cmd == "TYPE") {
            ftp_send(ctrl_fd, "200 Type set\r\n");
        } else if (cmd == "PWD" || cmd == "XPWD") {
            ftp_send(ctrl_fd, "257 \"" + cwd + "\" is current directory\r\n");
        } else if (cmd == "CWD" || cmd == "XCWD") {
            std::string next = resolve_ftp_path(cwd, arg);
            struct stat st{};
            if (stat(next.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                cwd = next;
                ftp_send(ctrl_fd, "250 Directory changed to " + cwd + "\r\n");
            } else {
                ftp_send(ctrl_fd, "550 Directory not found\r\n");
            }
        } else if (cmd == "CDUP") {
            if (cwd != "/") {
                size_t sl = cwd.find_last_of('/');
                cwd = (sl == 0 || sl == std::string::npos) ? "/" : cwd.substr(0, sl);
            }
            ftp_send(ctrl_fd, "250 Directory changed to " + cwd + "\r\n");
        } else if (cmd == "REST") {
            rest_offset = static_cast<off_t>(strtoull(arg.c_str(), nullptr, 10));
            ftp_send(ctrl_fd, "350 Restart position accepted\r\n");
        } else if (cmd == "SIZE") {
            std::string p = resolve_ftp_path(cwd, arg);
            struct stat st{};
            if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                ftp_send(ctrl_fd, "213 " + std::to_string(st.st_size) + "\r\n");
            } else {
                ftp_send(ctrl_fd, "550 File not found\r\n");
            }
        } else if (cmd == "PASV") {
            close_pasv();
            pasv_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
            if (pasv_listen_fd < 0) { ftp_send(ctrl_fd, "425 Cannot open passive socket\r\n"); continue; }
            struct sockaddr_in daddr{};
            daddr.sin_family = AF_INET;
            daddr.sin_addr.s_addr = htonl(INADDR_ANY);
            daddr.sin_port = 0;
            if (bind(pasv_listen_fd, reinterpret_cast<struct sockaddr*>(&daddr), sizeof(daddr)) != 0 ||
                listen(pasv_listen_fd, 1) != 0) {
                close_pasv();
                ftp_send(ctrl_fd, "425 Passive bind failed\r\n");
                continue;
            }
            socklen_t dlen = sizeof(daddr);
            getsockname(pasv_listen_fd, reinterpret_cast<struct sockaddr*>(&daddr), &dlen);
            uint16_t dport = ntohs(daddr.sin_port);

            struct sockaddr_in laddr{};
            socklen_t llen = sizeof(laddr);
            getsockname(ctrl_fd, reinterpret_cast<struct sockaddr*>(&laddr), &llen);
            uint32_t ip = ntohl(laddr.sin_addr.s_addr);
            char resp[128];
            snprintf(resp, sizeof(resp), "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)\r\n",
                     (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF,
                     (dport >> 8) & 0xFF, dport & 0xFF);
            ftp_send(ctrl_fd, resp);
        } else if (cmd == "LIST" || cmd == "NLST") {
            std::string dir_arg = arg;
            if (!dir_arg.empty() && dir_arg[0] == '-') dir_arg.clear();
            std::string target = resolve_ftp_path(cwd, dir_arg);
            int dfd = accept_data();
            if (dfd < 0) { ftp_send(ctrl_fd, "425 Use PASV first\r\n"); continue; }
            DIR* d = opendir(target.c_str());
            if (!d) {
                close(dfd);
                ftp_send(ctrl_fd, "550 Cannot open directory\r\n");
                continue;
            }
            ftp_send(ctrl_fd, "150 Opening data connection for directory list\r\n");
            struct dirent* ent;
            while ((ent = readdir(d)) != nullptr) {
                std::string n = ent->d_name;
                if (n == "." || n == "..") continue;
                if (cmd == "NLST") {
                    ftp_send(dfd, n + "\r\n");
                } else {
                    std::string full = (target == "/" ? "" : target) + "/" + n;
                    struct stat st{};
                    stat(full.c_str(), &st);
                    char row[512];
                    snprintf(row, sizeof(row), "%crwxr-xr-x 1 root wheel %12llu Jan 01 00:00 %s\r\n",
                             S_ISDIR(st.st_mode) ? 'd' : '-',
                             static_cast<unsigned long long>(st.st_size), n.c_str());
                    ftp_send(dfd, row);
                }
            }
            closedir(d);
            close(dfd);
            ftp_send(ctrl_fd, "226 Transfer complete\r\n");
        } else if (cmd == "ALLO") {
            alloc_hint = strtoull(arg.c_str(), nullptr, 10);
            ftp_send(ctrl_fd, "200 ALLO ok\r\n");
        } else if (cmd == "RETR") {
            std::string p = resolve_ftp_path(cwd, arg);
            const off_t rest = rest_offset;
            rest_offset = 0;   // counts for this command only, also when it fails
            struct stat kind{};
            if (stat(p.c_str(), &kind) == 0 && !S_ISREG(kind.st_mode)) {
                // A client that copies "/" must not read devices: that can block for ever or take lines from the kernel log
                close_pasv();
                ftp_send(ctrl_fd, "550 Not a regular file\r\n");
                continue;
            }
            int dfd = accept_data();
            if (dfd < 0) { ftp_send(ctrl_fd, "425 Use PASV first\r\n"); continue; }
            int ffd = open(p.c_str(), O_RDONLY);
            if (ffd < 0) {
                close(dfd);
                ftp_send(ctrl_fd, "550 Cannot open file\r\n");
                continue;
            }
            if (rest > 0) lseek(ffd, rest, SEEK_SET);
            ftp_send(ctrl_fd, "150 Opening binary data connection\r\n");
            struct stat rst{};
            fstat(ffd, &rst);
            uint64_t sent_total = 0;
            int xs = xfer_begin(p, false, static_cast<uint64_t>(rst.st_size));
            ftpx::Reply rep = ftpx::send_stream(
                [&](void* b, size_t n) -> long { return static_cast<long>(read(ffd, b, n)); },
                [&](const void* b, size_t n) -> long { return static_cast<long>(send(dfd, b, n, 0)); },
                [&](uint64_t t) { xfer_update(xs, t); }, &sent_total);
            xfer_end(xs, rep.code == 226);
            close(ffd);
            close(dfd);
            ftp_send(ctrl_fd, std::to_string(rep.code) + " " + rep.text + "\r\n");
        } else if (cmd == "STOR") {
            std::string raw_p = resolve_ftp_path(cwd, arg);
            std::string canon, reason;
            const off_t rest = rest_offset;
            const uint64_t announced = alloc_hint;
            rest_offset = 0;   // both count for this command only, also when it fails
            alloc_hint = 0;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_p, canon, reason)) {
                close_pasv();
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN: " + reason + "\r\n");
                continue;
            }
            int dfd = accept_data();
            if (dfd < 0) { ftp_send(ctrl_fd, "425 Use PASV first\r\n"); continue; }
            // Never replace a good file with a partial upload: write to a unique .part file and rename it into
            // place only after the transfer was verified. REST (resume) keeps writing in place, by design.
            {
                size_t sl = canon.find_last_of('/');
                cleanup_stale_parts(sl == 0 ? "/" : canon.substr(0, sl), 3600);
            }
            ftp_send(ctrl_fd, "150 Ok to send data\r\n");
            uint64_t got_total = 0;
            int xs = xfer_begin(canon, true, announced);
            ftpx::Reply rep;
            auto rx = [&](void* b, size_t n) -> long { return static_cast<long>(recv(dfd, b, n, 0)); };
            if (rest > 0) {
                int ffd = open(canon.c_str(), O_WRONLY | O_CREAT, 0644);
                if (ffd < 0) {
                    rep = {550, "Cannot open file for write"};
                } else {
                    lseek(ffd, rest, SEEK_SET);
                    std::vector<char> bufv(32768);   // heap: see ftp_transfer.hpp
                    char* const buf = bufv.data();
                    long n;
                    rep = {226, "Transfer complete"};
                    while ((n = rx(buf, bufv.size())) > 0) {
                        errno = 0;
                        if (write(ffd, buf, static_cast<size_t>(n)) != n) {
                            rep = ftpx::is_no_space_errno(errno) ? ftpx::Reply{452, "Disk full"}
                                                                  : ftpx::Reply{451, "Write error"};
                            break;
                        }
                        got_total += static_cast<uint64_t>(n);
                        xfer_update(xs, got_total);
                    }
                    if (n < 0 && rep.code == 226) rep = {426, "Connection closed; transfer aborted"};
                    if (rep.code == 226 && fsync(ffd) != 0) rep = {451, "Cannot flush file to disk"};
                    close(ffd);
                }
            } else {
                rep = ftpx::store_atomic(canon, unique_part_token(), announced, rx, posix_file_ops(),
                                         [&](uint64_t b) { xfer_update(xs, b); }, &got_total);
            }
            xfer_end(xs, rep.code == 226);
            close(dfd);
            if (rep.code != 226) {
                LogHub::instance().push("ftp", "WARN", "STOR " + canon + " failed: " + std::to_string(rep.code) + " " + rep.text);
            }
            ftp_send(ctrl_fd, std::to_string(rep.code) + " " + rep.text + "\r\n");
        } else if (cmd == "DELE") {
            std::string canon, reason;
            if (!SafetyGuard::instance().is_write_path_allowed(resolve_ftp_path(cwd, arg), canon, reason)) {
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN: " + reason + "\r\n");
            } else if (unlink(canon.c_str()) == 0) {
                ftp_send(ctrl_fd, "250 File deleted\r\n");
            } else {
                ftp_send(ctrl_fd, "550 Delete failed\r\n");
            }
        } else if (cmd == "MKD" || cmd == "XMKD") {
            std::string canon, reason;
            if (!SafetyGuard::instance().is_write_path_allowed(resolve_ftp_path(cwd, arg), canon, reason)) {
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN: " + reason + "\r\n");
            } else if (mkdir(canon.c_str(), 0755) == 0) {
                ftp_send(ctrl_fd, "257 \"" + canon + "\" created\r\n");
            } else {
                ftp_send(ctrl_fd, "550 MKD failed\r\n");
            }
        } else if (cmd == "RMD" || cmd == "XRMD") {
            std::string canon, reason;
            if (!SafetyGuard::instance().is_write_path_allowed(resolve_ftp_path(cwd, arg), canon, reason)) {
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN: " + reason + "\r\n");
            } else if (rmdir(canon.c_str()) == 0) {
                ftp_send(ctrl_fd, "250 Directory removed\r\n");
            } else {
                ftp_send(ctrl_fd, "550 RMD failed\r\n");
            }
        } else if (cmd == "SITE" && arg.size() > 6 && strncasecmp(arg.c_str(), "CHMOD ", 6) == 0) {
            const std::string rest = arg.substr(6);
            const size_t cut = rest.find(' ');
            mode_t mode = 0;
            std::string canon, reason;
            if (cut == std::string::npos || !parse_octal_mode(rest.substr(0, cut), mode)) {
                ftp_send(ctrl_fd, "501 Usage: SITE CHMOD <octal mode> <path>\r\n");
            } else if (!SafetyGuard::instance().is_write_path_allowed(resolve_ftp_path(cwd, rest.substr(cut + 1)), canon, reason)) {
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN: " + reason + "\r\n");
            } else if (chmod(canon.c_str(), mode) == 0) {
                ftp_send(ctrl_fd, "200 Mode changed\r\n");
            } else {
                ftp_send(ctrl_fd, "550 CHMOD failed\r\n");
            }
        } else if (cmd == "RNFR") {
            std::string canon, reason;
            if (!SafetyGuard::instance().is_write_path_allowed(resolve_ftp_path(cwd, arg), canon, reason)) {
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN: " + reason + "\r\n");
            } else {
                rnfr_path = canon;
                ftp_send(ctrl_fd, "350 Ready for RNTO\r\n");
            }
        } else if (cmd == "RNTO") {
            std::string canon, reason;
            if (rnfr_path.empty() || !SafetyGuard::instance().is_write_path_allowed(resolve_ftp_path(cwd, arg), canon, reason)) {
                ftp_send(ctrl_fd, "550 E_PATH_FORBIDDEN\r\n");
            } else if (rename(rnfr_path.c_str(), canon.c_str()) == 0) {
                rnfr_path.clear();
                ftp_send(ctrl_fd, "250 Rename successful\r\n");
            } else {
                ftp_send(ctrl_fd, "550 Rename failed\r\n");
            }
        } else if (cmd == "QUIT") {
            ftp_send(ctrl_fd, "221 Goodbye\r\n");
            break;
        } else {
            ftp_send(ctrl_fd, "502 Command not implemented\r\n");
        }
    }
    close_pasv();
}

} // namespace ps5mod
