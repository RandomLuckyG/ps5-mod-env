#include "net_server.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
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

struct ClientArg {
    NetServer* srv;
    int fd;
};

NetServer& NetServer::instance() {
    static NetServer inst;
    return inst;
}

bool NetServer::acquire_client_slot() {
    MutexGuard g(&slot_mu_);
    if (active_clients_.load() >= kMaxClients) return false;
    active_clients_.fetch_add(1);
    return true;
}

void NetServer::release_client_slot() {
    MutexGuard g(&slot_mu_);
    active_clients_.fetch_sub(1);
}

int NetServer::bind_with_shift(uint16_t preferred_port, uint16_t& bound_port_out) {
    for (uint16_t offset = 0; offset < 20; ++offset) {
        uint16_t port = static_cast<uint16_t>(preferred_port + offset);
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) return -1;
        int yes = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(port);

        if (bind(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 &&
            listen(s, 16) == 0) {
            bound_port_out = port;
            if (offset > 0) {
                LogHub::instance().push("daemon", "WARN",
                    "Port " + std::to_string(preferred_port) + " in use; shifted cleanly to " + std::to_string(port));
            }
            return s;
        }
        close(s);
    }
    return -1;
}

bool NetServer::start(uint16_t http_port, uint16_t bin_port) {
    if (running_.exchange(true)) return true;

    http_listen_fd_ = bind_with_shift(http_port, http_port_);
    if (http_listen_fd_ < 0) {
        running_.store(false);
        return false;
    }
    bin_listen_fd_ = bind_with_shift(bin_port, bin_port_);
    if (bin_listen_fd_ < 0) {
        close(http_listen_fd_);
        http_listen_fd_ = -1;
        running_.store(false);
        return false;
    }

    pthread_create(&http_tid_, nullptr, http_accept_fn, this);
    pthread_create(&bin_tid_, nullptr, bin_accept_fn, this);

    LogHub::instance().push("daemon", "INFO",
        "NetServer listening HTTP=" + std::to_string(http_port_) + " BIN=" + std::to_string(bin_port_));
    return true;
}

void NetServer::stop() {
    if (!running_.exchange(false)) return;
    if (http_listen_fd_ >= 0) { shutdown(http_listen_fd_, SHUT_RDWR); close(http_listen_fd_); http_listen_fd_ = -1; }
    if (bin_listen_fd_ >= 0)  { shutdown(bin_listen_fd_, SHUT_RDWR);  close(bin_listen_fd_);  bin_listen_fd_ = -1; }
    pthread_join(http_tid_, nullptr);
    pthread_join(bin_tid_, nullptr);
}

void* NetServer::http_accept_fn(void* arg) {
    static_cast<NetServer*>(arg)->http_accept_loop();
    return nullptr;
}

void* NetServer::bin_accept_fn(void* arg) {
    static_cast<NetServer*>(arg)->bin_accept_loop();
    return nullptr;
}

void* NetServer::http_client_fn(void* arg) {
    auto* ca = static_cast<ClientArg*>(arg);
    NetServer* srv = ca->srv;
    int fd = ca->fd;
    delete ca;
    srv->handle_http_client(fd);
    close(fd);
    srv->release_client_slot();
    return nullptr;
}

void* NetServer::bin_client_fn(void* arg) {
    auto* ca = static_cast<ClientArg*>(arg);
    NetServer* srv = ca->srv;
    int fd = ca->fd;
    delete ca;
    srv->handle_bin_client(fd);
    close(fd);
    srv->release_client_slot();
    return nullptr;
}

void NetServer::http_accept_loop() {
    while (running_.load()) {
        struct sockaddr_in cli{};
        socklen_t clilen = sizeof(cli);
        int cfd = accept(http_listen_fd_, reinterpret_cast<struct sockaddr*>(&cli), &clilen);
        if (cfd < 0) {
            if (!running_.load()) break;
            usleep(10000);
            continue;
        }
        if (!acquire_client_slot()) {
            const char* busy = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(cfd, busy, strlen(busy), 0);
            close(cfd);
            continue;
        }
        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        auto* ca = new ClientArg{this, cfd};
        if (pthread_create(&tid, &attr, http_client_fn, ca) != 0) {
            delete ca;
            close(cfd);
            release_client_slot();
        }
        pthread_attr_destroy(&attr);
    }
}

void NetServer::bin_accept_loop() {
    while (running_.load()) {
        struct sockaddr_in cli{};
        socklen_t clilen = sizeof(cli);
        int cfd = accept(bin_listen_fd_, reinterpret_cast<struct sockaddr*>(&cli), &clilen);
        if (cfd < 0) {
            if (!running_.load()) break;
            usleep(10000);
            continue;
        }
        if (!acquire_client_slot()) {
            close(cfd);
            continue;
        }
        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        auto* ca = new ClientArg{this, cfd};
        if (pthread_create(&tid, &attr, bin_client_fn, ca) != 0) {
            delete ca;
            close(cfd);
            release_client_slot();
        }
        pthread_attr_destroy(&attr);
    }
}

static std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex_nibble(s[i + 1]);
            int lo = hex_nibble(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        } else if (s[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

static void parse_query_params(const std::string& q, std::unordered_map<std::string, std::string>& out) {
    size_t i = 0;
    while (i < q.size()) {
        size_t amp = q.find('&', i);
        if (amp == std::string::npos) amp = q.size();
        std::string pair = q.substr(i, amp - i);
        size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            out[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
        } else if (!pair.empty()) {
            out[url_decode(pair)] = "";
        }
        i = amp + 1;
    }
}

static bool send_all(int fd, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

// ---- Local PKG hosting: the console installer fetches packages over HTTP (Range) from 127.0.0.1 ----
static pthread_mutex_t g_lpkg_mu = PTHREAD_MUTEX_INITIALIZER;
static std::map<std::string, std::string> g_lpkg_map;
static uint64_t g_lpkg_seq = 0;

std::string NetServer::register_local_pkg(const std::string& path) {
    pthread_mutex_lock(&g_lpkg_mu);
    if (g_lpkg_map.size() >= 32) g_lpkg_map.erase(g_lpkg_map.begin());
    std::string tok = std::to_string(static_cast<unsigned long long>(time(nullptr))) + "_" + std::to_string(++g_lpkg_seq);
    g_lpkg_map[tok] = path;
    pthread_mutex_unlock(&g_lpkg_mu);
    return "http://127.0.0.1:" + std::to_string(http_port_) + "/localpkg/" + tok + "/package.pkg";
}

static void serve_local_pkg(int fd, const HttpRequest& req) {
    // Loopback only; the token is unguessable and was minted by an authenticated /pkg/install call.
    struct sockaddr_in peer{};
    socklen_t pl = sizeof(peer);
    bool loop = getpeername(fd, reinterpret_cast<struct sockaddr*>(&peer), &pl) == 0 &&
                peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
    std::string rest = req.path.substr(10), tok = rest.substr(0, rest.find('/')), path;
    pthread_mutex_lock(&g_lpkg_mu);
    auto it = g_lpkg_map.find(tok);
    if (it != g_lpkg_map.end()) path = it->second;
    pthread_mutex_unlock(&g_lpkg_mu);
    auto fail = [&](const char* st) {
        std::string r = std::string("HTTP/1.1 ") + st + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send(fd, r.data(), r.size(), 0);
    };
    int ffd = (loop && !path.empty()) ? open(path.c_str(), O_RDONLY) : -1;
    if (ffd < 0) { fail("404 Not Found"); return; }
    struct stat st{};
    fstat(ffd, &st);
    int64_t fsz = st.st_size, start = 0, end = fsz - 1;
    bool ranged = false;
    auto rh = req.headers.find("range");
    if (rh != req.headers.end()) {
        size_t eq = rh->second.find("bytes=");
        size_t dash = rh->second.find('-', eq == std::string::npos ? 0 : eq);
        if (eq != std::string::npos && dash != std::string::npos) {
            ranged = true;
            start = strtoll(rh->second.c_str() + eq + 6, nullptr, 10);
            std::string es = rh->second.substr(dash + 1);
            if (!es.empty()) end = strtoll(es.c_str(), nullptr, 10);
        }
    }
    if (end >= fsz) end = fsz - 1;
    if (start < 0 || start > end) { close(ffd); fail("416 Range Not Satisfiable"); return; }
    int64_t len = end - start + 1;
    struct timeval tv{60, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    std::string h = ranged ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
    h += "Content-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\n";
    if (ranged) h += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(fsz) + "\r\n";
    h += "Content-Length: " + std::to_string(len) + "\r\nConnection: close\r\n\r\n";
    send(fd, h.data(), h.size(), 0);
    if (req.method == "GET") {
        lseek(ffd, static_cast<off_t>(start), SEEK_SET);
        std::vector<char> buf(256 * 1024);
        int64_t rem = len;
        while (rem > 0) {
            ssize_t n = read(ffd, buf.data(), static_cast<size_t>(std::min<int64_t>(rem, static_cast<int64_t>(buf.size()))));
            if (n <= 0) break;
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = send(fd, buf.data() + off, static_cast<size_t>(n - off), 0);
                if (w <= 0) { rem = 0; break; }
                off += w;
            }
            rem -= n;
        }
    }
    close(ffd);
}

void NetServer::handle_http_client(int fd) {
    struct timeval tv{10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string raw;
    char buf[4096];
    size_t hdr_end = std::string::npos;
    size_t content_length = 0;
    constexpr size_t kMaxBody = 32 * 1024 * 1024;
    // Bodies above this size are only read after the PIN in X-API-Key checks out, so an
    // unauthenticated client cannot make the daemon buffer tens of MB per connection.
    constexpr size_t kMaxPreAuthBody = 64 * 1024;
    std::string key_header;
    bool preauth_rejected = false;
    const std::string peer = peer_address(fd);

    while (raw.size() < kMaxBody + 64 * 1024) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (hdr_end == std::string::npos) {
            hdr_end = raw.find("\r\n\r\n");
            if (hdr_end != std::string::npos) {
                std::string hdrs = raw.substr(0, hdr_end);
                // Case-insensitive Content-Length scan
                size_t p = 0;
                while (p < hdrs.size()) {
                    size_t nl = hdrs.find("\r\n", p);
                    if (nl == std::string::npos) nl = hdrs.size();
                    std::string line = hdrs.substr(p, nl - p);
                    if (line.size() > 10) {
                        std::string lowk = line.substr(0, 10);
                        for (char& c : lowk) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                        if (lowk == "x-api-key:") {
                            key_header = line.substr(10);
                            while (!key_header.empty() && isspace(static_cast<unsigned char>(key_header.front())))
                                key_header.erase(0, 1);
                        }
                    }
                    if (line.size() > 15) {
                        std::string low = line.substr(0, 15);
                        for (char& c : low) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                        if (low == "content-length:") {
                            content_length = static_cast<size_t>(strtoull(line.c_str() + 15, nullptr, 10));
                        }
                    }
                    p = nl + 2;
                }
                if (content_length > kMaxBody) break;
                if (content_length > kMaxPreAuthBody &&
                    !SafetyGuard::instance().check_api_key(key_header, peer)) {
                    preauth_rejected = true;
                    break;
                }
                if (raw.size() >= hdr_end + 4 + content_length) break;
            }
        } else if (raw.size() >= hdr_end + 4 + content_length) {
            break;
        }
    }

    if (hdr_end == std::string::npos) return;

    HttpRequest req;
    req.peer = peer;
    size_t first_nl = raw.find("\r\n");
    std::string req_line = raw.substr(0, first_nl);
    size_t sp1 = req_line.find(' ');
    size_t sp2 = (sp1 != std::string::npos) ? req_line.find(' ', sp1 + 1) : std::string::npos;
    if (sp1 == std::string::npos || sp2 == std::string::npos) return;

    req.method = req_line.substr(0, sp1);
    std::string full_target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t qpos = full_target.find('?');
    if (qpos != std::string::npos) {
        req.path = full_target.substr(0, qpos);
        req.query = full_target.substr(qpos + 1);
        parse_query_params(req.query, req.params);
    } else {
        req.path = full_target;
    }

    size_t pos = first_nl + 2;
    while (pos < hdr_end) {
        size_t nl = raw.find("\r\n", pos);
        if (nl == std::string::npos || nl > hdr_end) nl = hdr_end;
        std::string line = raw.substr(pos, nl - pos);
        size_t col = line.find(':');
        if (col != std::string::npos) {
            std::string k = line.substr(0, col);
            for (char& c : k) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            std::string v = line.substr(col + 1);
            while (!v.empty() && isspace(static_cast<unsigned char>(v.front()))) v.erase(0, 1);
            req.headers[k] = v;
        }
        pos = nl + 2;
    }

    if (content_length > 0 && raw.size() >= hdr_end + 4) {
        size_t avail = std::min(content_length, raw.size() - (hdr_end + 4));
        req.body = raw.substr(hdr_end + 4, avail);
    }

    if ((req.method == "GET" || req.method == "HEAD") && req.path.compare(0, 10, "/localpkg/") == 0) {
        serve_local_pkg(fd, req);
        return;
    }

    // Never act on a truncated or oversized body (a partial PUT must not reach disk)
    HttpResponse resp;
    if (preauth_rejected) {
        resp.status = 401;
        resp.body = err_resp("E_UNAUTHORIZED",
            "Bodies over 64 KB need a valid 6-digit PIN in X-API-Key before they are read.");
    } else if (content_length > kMaxBody) {
        resp.status = 413;
        resp.body = err_resp("E_TOO_LARGE", "Request body exceeds 32 MB; use FTP :1337");
    } else if (req.body.size() != content_length) {
        resp.status = 400;
        resp.body = err_resp("E_INCOMPLETE_BODY", "Body shorter than Content-Length; nothing was written");
    } else {
        SafetyGuard::take_backup_warning();   // drop anything left over on this thread
        resp = dispatch(req);
        // A failed automatic save backup must be visible to the caller (new field, existing fields untouched)
        const std::string bw = SafetyGuard::take_backup_warning();
        if (!bw.empty() && resp.status == 200) json_append_field(resp.body, "backup_warning", json_str(bw));
    }
    const char* status_text = "OK";
    if (resp.status == 400) status_text = "Bad Request";
    else if (resp.status == 401) status_text = "Unauthorized";
    else if (resp.status == 403) status_text = "Forbidden";
    else if (resp.status == 404) status_text = "Not Found";
    else if (resp.status == 413) status_text = "Payload Too Large";
    else if (resp.status == 500) status_text = "Internal Server Error";

    std::string out_hdr = "HTTP/1.1 " + std::to_string(resp.status) + " " + status_text + "\r\n"
                          "Content-Type: " + resp.content_type + "\r\n"
                          "Content-Length: " + std::to_string(resp.body.size()) + "\r\n"
                          "Cache-Control: no-store, no-cache, must-revalidate\r\n"
                          "Connection: close\r\n\r\n";
    send_all(fd, out_hdr.data(), out_hdr.size());
    if (!resp.body.empty()) {
        send_all(fd, resp.body.data(), resp.body.size());
    }
}

static std::string proc_to_json(const ProcInfo& p) {
    return "{\"pid\":" + std::to_string(p.pid) +
           ",\"ppid\":" + std::to_string(p.ppid) +
           ",\"app_id\":" + std::to_string(p.app_id) +
           ",\"title_id\":" + json_str(p.title_id) +
           ",\"app_ver\":" + json_str(p.app_ver) +
           ",\"comm\":" + json_str(p.comm) +
           ",\"state\":" + json_str(p.state) +
           ",\"rss_bytes\":" + std::to_string(p.rss_bytes) +
           ",\"vsize_bytes\":" + std::to_string(p.vsize_bytes) +
           ",\"image_base\":" + json_str(hex_u64(p.image_base)) +
           ",\"image_size\":" + std::to_string(p.image_size) + "}";
}

static pid_t resolve_pid_arg(const JsonVal& body, const HttpRequest& req) {
    if (body.has("pid") && body.i64("pid", -1) > 0) return static_cast<pid_t>(body.i64("pid"));
    auto it = req.params.find("pid");
    if (it != req.params.end() && !it->second.empty()) return static_cast<pid_t>(atoi(it->second.c_str()));
    ProcInfo g;
    if (MemEngine::instance().get_active_game(g)) return g.pid;
    return -1;
}

static std::string build_snapshot_data(bool include_capture, uint64_t since_id, uint64_t prev_frame_hash) {
    ProcInfo g;
    bool has_game = MemEngine::instance().get_active_game(g);
    auto tel = ConsoleIO::instance().get_telemetry();
    auto mods = Injector::instance().list_injected();
    auto patches = Injector::instance().list_patches();
    auto freezes = MemEngine::instance().list_freezes();
    auto vfs = VfsSaveManager::instance().list_redirects();
    auto crash = ConsoleIO::instance().last_crash();

    std::string mods_j = "[";
    for (size_t i = 0; i < mods.size(); ++i) {
        if (i) mods_j += ",";
        mods_j += "{\"id\":" + std::to_string(mods[i].id) + ",\"pid\":" + std::to_string(mods[i].pid) +
                  ",\"path\":" + json_str(mods[i].path) + ",\"method\":" + json_str(mods[i].method) +
                  ",\"base\":" + json_str(hex_u64(mods[i].base_addr)) +
                  ",\"healthy_500ms\":" + (mods[i].healthy_500ms ? "true" : "false") +
                  ",\"healthy_3000ms\":" + (mods[i].healthy_3000ms ? "true" : "false") + "}";
    }
    mods_j += "]";

    std::string patches_j = "[";
    for (size_t i = 0; i < patches.size(); ++i) {
        if (i) patches_j += ",";
        patches_j += "{\"id\":" + std::to_string(patches[i].id) + ",\"name\":" + json_str(patches[i].name) +
                     ",\"addr\":" + json_str(hex_u64(patches[i].addr)) +
                     ",\"rva\":" + json_str(hex_u64(patches[i].rva)) +
                     ",\"active\":" + (patches[i].active ? "true" : "false") +
                     ",\"is_probe\":" + (patches[i].is_probe ? "true" : "false") + "}";
    }
    patches_j += "]";

    std::string freezes_j = "[";
    for (size_t i = 0; i < freezes.size(); ++i) {
        if (i) freezes_j += ",";
        freezes_j += "{\"id\":" + std::to_string(freezes[i].id) +
                     ",\"addr\":" + json_str(hex_u64(freezes[i].addr)) +
                     ",\"bytes\":" + json_str(hex_encode(freezes[i].bytes.data(), freezes[i].bytes.size())) + "}";
    }
    freezes_j += "]";

    std::string vfs_j = "[";
    for (size_t i = 0; i < vfs.size(); ++i) {
        if (i) vfs_j += ",";
        vfs_j += "{\"id\":" + std::to_string(vfs[i].id) +
                 ",\"orig\":" + json_str(vfs[i].original_path) +
                 ",\"target\":" + json_str(vfs[i].target_path) + "}";
    }
    vfs_j += "]";

    std::string cap_j = "null";
    uint64_t fhash = ConsoleIO::instance().last_frame_hash();
    if (include_capture) {
        CaptureResult cr;
        std::string cerr;
        bool ok = ConsoleIO::instance().capture_screen(false, 0, 0, 0, 0, cr, cerr);
        fhash = cr.frame_hash;
        if (ok && (prev_frame_hash == 0 || fhash != prev_frame_hash)) {
            cap_j = "{\"format\":" + json_str(cr.format) +
                    ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) +
                    ",\"skipped\":false,\"b64\":" + json_str(base64_encode(cr.bytes.data(), cr.bytes.size())) + "}";
        } else if (ok) {
            cap_j = "{\"format\":" + json_str(cr.format) +
                    ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) +
                    ",\"skipped\":true}";
        }
    }

    std::string logs_j = LogHub::instance().query_json(since_id, "all", "", 15);

    return "{"
           "\"version\":" + json_str(PS5_MOD_ENV_VERSION) + ","
           "\"log_cursor\":" + std::to_string(LogHub::instance().latest_id()) + ","
           "\"frame_hash\":" + json_str(hex_u64(fhash)) + ","
           "\"game\":" + (has_game ? proc_to_json(g) : "null") + ","
           "\"modules\":" + mods_j + ","
           "\"patches\":" + patches_j + ","
           "\"freezes\":" + freezes_j + ","
           "\"vfs\":" + vfs_j + ","
           "\"perf\":{\"soc_temp_c\":" + std::to_string(tel.soc_temp_c) +
           ",\"cpu_temp_c\":" + std::to_string(tel.cpu_temp_c) +
           ",\"cpu_freq_mhz\":" + std::to_string(tel.cpu_freq_mhz) +
           ",\"game_rss_bytes\":" + std::to_string(tel.game_rss_bytes) +
           ",\"fw_version\":" + json_str(hex_u64(tel.fw_version)) + "},"
           "\"crash\":{\"has_crash\":" + std::string(crash.has_crash ? "true" : "false") +
           ",\"fault_rva\":" + json_str(hex_u64(crash.fault_rva)) +
           ",\"excerpt\":" + json_str(crash.klog_excerpt) + "},"
           "\"logs\":" + logs_j + ","
           "\"capture\":" + cap_j +
           "}";
}

// Host must be an address or a LAN-only name: a public domain here means DNS rebinding.
static bool is_local_host_header(const std::string& host) {
    std::string h = host.substr(0, host.find(':'));
    for (char& c : h) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (h.empty() || h == "localhost" || h == "ps5") return true;
    if (h.size() > 6 && h.compare(h.size() - 6, 6, ".local") == 0) return true;
    struct in_addr ip{};
    return inet_pton(AF_INET, h.c_str(), &ip) == 1;
}

static std::string header_value(const HttpRequest& req, const char* name) {
    auto it = req.headers.find(name);
    if (it == req.headers.end()) return "";
    std::string v = it->second;
    while (!v.empty() && isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
    return v;
}

HttpResponse NetServer::dispatch(const HttpRequest& req) {
    HttpResponse resp;

    // CORS preflight
    if (req.method == "OPTIONS") {
        resp.status = 200;
        resp.body = "";
        return resp;
    }

    const std::string host = header_value(req, "host");
    const std::string origin = header_value(req, "origin");
    if (!is_local_host_header(host) || (!origin.empty() && origin != "http://" + host)) {
        resp.status = 403;
        resp.body = err_resp("E_ORIGIN_FORBIDDEN", "Cross-origin request rejected");
        return resp;
    }

    // Embedded WebUI shell (unauthenticated static page; JS prompts for X-API-Key)
    if (req.method == "GET" && req.path == "/") {
        resp.content_type = "text/html; charset=utf-8";
        resp.body = kWebUIHtml;
        return resp;
    }

    if (req.method == "GET" && req.path == "/health") {
        resp.body = ok_resp("{\"status\":\"up\",\"version\":" + json_str(PS5_MOD_ENV_VERSION) +
                            ",\"http_port\":" + std::to_string(http_port_) +
                            ",\"bin_port\":" + std::to_string(bin_port_) +
                            ",\"ftp_port\":" + std::to_string(FtpServer::instance().active_port()) + "}");
        return resp;
    }

    // Everything below requires the API key. ?key= is accepted only for screenshots (<img> tags).
    std::string key = header_value(req, "x-api-key");
    if (key.empty() && req.method == "GET" && req.path.compare(0, 8, "/capture") == 0 && req.params.count("key")) {
        key = req.params.at("key");
    }
    if (!SafetyGuard::instance().check_api_key(key, req.peer)) {
        resp.status = 401;
        resp.body = err_resp("E_UNAUTHORIZED",
            "Send the 6-digit PIN in X-API-Key (startup notification, or config.json). 5 wrong tries lock access for 60 s.");
        return resp;
    }
    JsonVal jbody;
    if (!req.body.empty() && req.path != "/fs" &&
        req.body.find_first_not_of(" \t\r\n") != std::string::npos) {
        size_t bad_at = 0;
        if (!parse_json_pos(req.body, jbody, &bad_at)) {
            resp.status = 400;
            resp.body = err_resp("E_BAD_JSON", "Request body is not valid JSON (error near byte " +
                                 std::to_string(bad_at) + "); send an empty body or a JSON object");
            return resp;
        }
    }

    // === AI CONTROL PLANE ===
    if (req.method == "GET" && req.path == "/ai/capabilities") {
        std::string data = "{"
            "\"version\":" + json_str(PS5_MOD_ENV_VERSION) + ","
            "\"http_port\":" + std::to_string(http_port_) + ","
            "\"bin_port\":" + std::to_string(bin_port_) + ","
            "\"ftp_port\":" + std::to_string(FtpServer::instance().active_port()) + ","
            "\"services\":" + ConsoleIO::instance().detect_services_json() + ","
            "\"safety\":{\"fs_write_whitelist\":[\"/data/\",\"/mnt/usb0/\"],\"game_proc_lock\":true,\"unsafe_mode\":" +
            std::string(SafetyGuard::instance().config().unsafe_mode ? "true" : "false") + "},"
            "\"workflows\":[\"Dump/Scan -> Watchpoint -> Host Disasm/XREF -> Generate AOB/Patch -> Probe & Auto-Revert -> Verify via Cropped Screenshot & Perf\"],"
            "\"endpoints\":["
            "\"GET /ai/capabilities\",\"GET /ai/snapshot\",\"GET /ai/delta\",\"POST /wait/until\","
            "\"GET/PUT/DELETE /fs\",\"GET /logs\",\"POST /logs/ingest\","
            "\"GET /proc/list\",\"GET /proc/active\",\"GET /proc/vmmap\","
            "\"POST /mem/read\",\"POST /mem/write\",\"POST /mem/batch\",\"POST /mem/read_struct\",\"POST /mem/window\","
            "\"POST /mem/freeze\",\"DELETE /mem/freeze\",\"POST /mem/freeze/clear\",\"GET /mem/freeze\",\"GET /mem/dump_eboot\","
            "\"POST /scan/aob\",\"POST /scan/value\",\"POST /scan/reset\","
            "\"POST /watchpoint/set\",\"POST /watchpoint/clear\","
            "\"POST /exec/alloc_cave\",\"POST /exec/call\",\"GET /exec/log\","
            "\"POST /sprx/inject\",\"GET /sprx/list\","
            "\"POST /patch/apply\",\"POST /patch/probe\",\"POST /patch/rollback\",\"POST /patch/rollback_all\",\"POST /patch/clear_cache\",\"GET /patch/list\",\"POST /patch/load_xml\","
            "\"POST /vfs/add\",\"DELETE /vfs/remove\",\"GET /vfs/list\","
            "\"POST /save/backup\",\"POST /save/restore\",\"GET /save/list\","
            "\"POST /console/kill\",\"POST /console/launch\",\"POST /console/restart\",\"POST /console/reboot\",\"GET /console/crash\","
            "\"POST /pad/inject\",\"POST /pad/combo\",\"POST /pad/record/start\",\"POST /pad/record/stop\",\"POST /pad/replay\","
            "\"GET /capture\",\"GET /perf\",\"POST /overlay\",\"GET /overlay\",\"POST /selftest/run\""
            "]}";
        resp.body = ok_resp(data);
        return resp;
    }

    if (req.method == "GET" && req.path == "/ai/snapshot") {
        bool cap = (req.params.count("capture") && req.params.at("capture") == "1");
        resp.body = ok_resp(build_snapshot_data(cap, 0, 0));
        return resp;
    }

    if (req.method == "GET" && req.path == "/ai/delta") {
        uint64_t since = req.params.count("since_id") ? strtoull(req.params.at("since_id").c_str(), nullptr, 10) : 0;
        uint64_t fhash = req.params.count("frame_hash") ? strtoull(req.params.at("frame_hash").c_str(), nullptr, 16) : 0;
        bool cap = (req.params.count("capture") && req.params.at("capture") == "1");
        resp.body = ok_resp(build_snapshot_data(cap, since, fhash));
        return resp;
    }

    if (req.method == "POST" && req.path == "/wait/until") {
        std::string cond = jbody.str("condition", "process_active");
        uint32_t timeout_ms = static_cast<uint32_t>(jbody.i64("timeout_ms", 5000));
        if (timeout_ms > 30000) timeout_ms = 30000;
        uint64_t deadline = monotonic_ms() + timeout_ms;

        if (cond == "process_active") {
            std::string want_tid = jbody.str("title_id", "");
            while (monotonic_ms() < deadline) {
                ProcInfo g;
                if (MemEngine::instance().get_active_game(g) && (want_tid.empty() || g.title_id == want_tid)) {
                    resp.body = ok_resp("{\"matched\":true,\"game\":" + proc_to_json(g) + "}");
                    return resp;
                }
                usleep(50000);
            }
            resp.body = err_resp("E_TIMEOUT", "Timed out waiting for process_active");
            return resp;
        }
        if (cond == "log_regex") {
            std::string pattern = jbody.str("regex", "");
            uint64_t since = jbody.u64("since_id", LogHub::instance().latest_id());
            while (monotonic_ms() < deadline) {
                auto entries = LogHub::instance().query(since, jbody.str("source", "all"), pattern, 5);
                if (!entries.empty()) {
                    resp.body = ok_resp("{\"matched\":true,\"entry_id\":" + std::to_string(entries.front().id) +
                                        ",\"msg\":" + json_str(entries.front().message) + "}");
                    return resp;
                }
                usleep(50000);
            }
            resp.body = err_resp("E_TIMEOUT", "Timed out waiting for log_regex");
            return resp;
        }
        if (cond == "mem_equals") {
            pid_t pid = resolve_pid_arg(jbody, req);
            uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
            std::vector<uint8_t> want;
            hex_decode(jbody.str("hex", ""), want);
            std::vector<uint8_t> cur(want.size());
            while (monotonic_ms() < deadline && !want.empty()) {
                std::string rerr;
                if (MemEngine::instance().read_mem(pid, addr, cur.data(), cur.size(), rerr) && cur == want) {
                    resp.body = ok_resp("{\"matched\":true,\"addr\":" + json_str(hex_u64(addr)) + "}");
                    return resp;
                }
                usleep(50000);
            }
            resp.body = err_resp("E_TIMEOUT", "Timed out waiting for mem_equals");
            return resp;
        }
        resp.status = 400;
        resp.body = err_resp("E_INVALID_ARG", "Unknown condition: " + cond);
        return resp;
    }

    // === FILESYSTEM (/fs) ===
    if (req.path == "/fs") {
        std::string raw_path = req.params.count("path") ? req.params.at("path") : "";
        if (raw_path.empty()) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "Query param ?path=... required");
            return resp;
        }

        if (req.method == "GET") {
            std::string canon, perr;
            if (!SafetyGuard::instance().is_read_path_allowed(raw_path, canon, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return resp;
            }
            struct stat st{};
            if (stat(canon.c_str(), &st) != 0) {
                resp.status = 404;
                resp.body = err_resp("E_FILE_NOT_FOUND", "Path not found: " + canon);
                return resp;
            }
            if (S_ISDIR(st.st_mode)) {
                DIR* d = opendir(canon.c_str());
                if (!d) {
                    resp.status = 500;
                    resp.body = err_resp("E_FS_READ", "Failed to open directory");
                    return resp;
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
                return resp;
            }

            int fd = open(canon.c_str(), O_RDONLY);
            if (fd < 0) {
                resp.status = 500;
                resp.body = err_resp("E_FS_READ", "Failed to open file");
                return resp;
            }
            if (st.st_size > 32 * 1024 * 1024) {
                close(fd);
                resp.status = 413;
                resp.body = err_resp("E_FILE_TOO_LARGE", "File exceeds 32 MB; download it over FTP :1337");
                return resp;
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
            return resp;
        }

        if (req.method == "PUT") {
            std::string canon, perr;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_path, canon, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return resp;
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
                return resp;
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
                return resp;
            }
            resp.body = ok_resp("{\"path\":" + json_str(canon) + ",\"bytes_written\":" + std::to_string(written) + "}");
            return resp;
        }

        if (req.method == "DELETE") {
            std::string canon, perr;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_path, canon, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return resp;
            }
            if (unlink(canon.c_str()) != 0 && rmdir(canon.c_str()) != 0) {
                resp.status = 404;
                resp.body = err_resp("E_FS_DELETE", std::string("delete failed: ") + strerror(errno));
                return resp;
            }
            resp.body = ok_resp("{\"deleted\":" + json_str(canon) + "}");
            return resp;
        }

        if (req.method == "POST") {
            std::string dest_raw = req.params.count("dest") ? req.params.at("dest") : "";
            std::string canon_src, canon_dst, perr;
            if (!SafetyGuard::instance().is_write_path_allowed(raw_path, canon_src, perr) ||
                !SafetyGuard::instance().is_write_path_allowed(dest_raw, canon_dst, perr)) {
                resp.status = 403;
                resp.body = err_resp("E_PATH_FORBIDDEN", perr);
                return resp;
            }
            if (rename(canon_src.c_str(), canon_dst.c_str()) != 0) {
                resp.status = 500;
                resp.body = err_resp("E_FS_RENAME", std::string("rename failed: ") + strerror(errno));
                return resp;
            }
            resp.body = ok_resp("{\"from\":" + json_str(canon_src) + ",\"to\":" + json_str(canon_dst) + "}");
            return resp;
        }
    }

    // === LOG HUB ===
    if (req.method == "GET" && req.path == "/logs") {
        uint64_t since = req.params.count("since_id") ? strtoull(req.params.at("since_id").c_str(), nullptr, 10) : 0;
        std::string src = req.params.count("source") ? req.params.at("source") : "all";
        std::string rx  = req.params.count("filter") ? req.params.at("filter") : "";
        size_t tail     = req.params.count("tail") ? static_cast<size_t>(strtoull(req.params.at("tail").c_str(), nullptr, 10)) : 50;
        resp.body = ok_resp("{\"latest_id\":" + std::to_string(LogHub::instance().latest_id()) +
                            ",\"entries\":" + LogHub::instance().query_json(since, src, rx, tail) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/logs/ingest") {
        uint64_t id = LogHub::instance().push(jbody.str("source", "sprx"), jbody.str("level", "INFO"), jbody.str("msg", ""));
        resp.body = ok_resp("{\"id\":" + std::to_string(id) + "}");
        return resp;
    }

    // === PROCESS & VM_MAP ===
    if (req.method == "GET" && req.path == "/proc/list") {
        auto procs = MemEngine::instance().list_processes();
        std::string arr = "[";
        for (size_t i = 0; i < procs.size(); ++i) {
            if (i) arr += ",";
            arr += proc_to_json(procs[i]);
        }
        arr += "]";
        resp.body = ok_resp("{\"processes\":" + arr + "}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/proc/active") {
        ProcInfo g;
        if (!MemEngine::instance().get_active_game(g)) {
            resp.body = err_resp("E_NO_ACTIVE_GAME", "No active PPSA*/CUSA* game process found");
            return resp;
        }
        resp.body = ok_resp(proc_to_json(g));
        return resp;
    }
    if (req.method == "GET" && req.path == "/proc/vmmap") {
        pid_t pid = resolve_pid_arg(jbody, req);
        auto vmas = MemEngine::instance().get_vm_map(pid);
        std::string arr = "[";
        for (size_t i = 0; i < vmas.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"start\":" + json_str(hex_u64(vmas[i].start)) +
                   ",\"end\":" + json_str(hex_u64(vmas[i].end)) +
                   ",\"size\":" + std::to_string(vmas[i].end - vmas[i].start) +
                   ",\"prot\":" + std::to_string(vmas[i].prot) +
                   ",\"type\":" + std::to_string(vmas[i].type) +
                   ",\"name\":" + json_str(vmas[i].name) + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"vmas\":" + arr + "}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/proc/modules") {
        pid_t pid = resolve_pid_arg(jbody, req);
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"modules\":" +
                            MemEngine::instance().list_modules_json(pid) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/proc/dlsym") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = 0;
        std::string err;
        if (!MemEngine::instance().resolve_module_symbol(
                pid, jbody.str("module", "libkernel.sprx"), jbody.str("symbol", ""),
                jbody.boolean("is_nid", false), addr, err)) {
            resp.body = err_resp("E_DLSYM", err);
            return resp;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"addr\":" + json_str(hex_u64(addr)) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/mem/dissect") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        bool ok = false;
        std::string err;
        std::string data = MemEngine::instance().dissect_struct_json(
            pid, addr, static_cast<size_t>(jbody.u64("size", 256)), jbody.boolean("diff_prev", false), ok, err);
        resp.body = ok ? ok_resp(data) : err_resp("E_MEM_READ", err);
        return resp;
    }

    // === MEMORY R/W / BATCH / STRUCT / WINDOW / FREEZE / DUMP ===
    if (req.method == "POST" && req.path == "/mem/read") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        size_t len = static_cast<size_t>(std::min<uint64_t>(jbody.u64("len", 16), 4 * 1024 * 1024));
        std::vector<uint8_t> buf(len);
        std::string err;
        MemEngine::set_device_reads(jbody.boolean("allow_device", false));
        bool rd_ok = MemEngine::instance().read_mem(pid, addr, buf.data(), len, err);
        MemEngine::set_device_reads(false);
        if (!rd_ok) {
            resp.body = err_resp("E_MEM_READ", err);
            return resp;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"addr\":" + json_str(hex_u64(addr)) +
                            ",\"hex\":" + json_str(hex_encode(buf.data(), len)) + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/mem/write") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        std::vector<uint8_t> bytes;
        if (!hex_decode(jbody.str("hex", ""), bytes) || bytes.empty()) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "Valid non-empty hex string required");
            return resp;
        }
        std::string ec, eh;
        if (!MemEngine::instance().write_mem(pid, addr, bytes.data(), bytes.size(), ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"addr\":" + json_str(hex_u64(addr)) +
                            ",\"written\":" + std::to_string(bytes.size()) + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/mem/batch") {
        pid_t pid = resolve_pid_arg(jbody, req);
        const JsonVal* ops = jbody.get("ops");
        if (!ops || ops->type != JsonVal::Array) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "ops array required");
            return resp;
        }
        std::string arr = "[";
        for (size_t i = 0; i < ops->aval.size(); ++i) {
            if (i) arr += ",";
            const auto& op = ops->aval[i];
            std::string kind = op.str("op", "read");
            uint64_t addr = MemEngine::instance().resolve_addr(pid, op.u64("addr", 0), op.boolean("is_rva", false));
            if (kind == "read") {
                size_t len = static_cast<size_t>(std::min<uint64_t>(op.u64("len", 8), 65536));
                std::vector<uint8_t> buf(len);
                std::string err;
                bool ok = MemEngine::instance().read_mem(pid, addr, buf.data(), len, err);
                arr += "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"addr\":" + json_str(hex_u64(addr)) +
                       ",\"hex\":" + json_str(ok ? hex_encode(buf.data(), len) : "") + "}";
            } else {
                std::vector<uint8_t> bytes;
                hex_decode(op.str("hex", ""), bytes);
                std::string ec, eh;
                bool ok = MemEngine::instance().write_mem(pid, addr, bytes.data(), bytes.size(), ec, eh);
                arr += "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"code\":" + json_str(ok ? "E_OK" : ec) + "}";
            }
        }
        arr += "]";
        resp.body = ok_resp("{\"results\":" + arr + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/mem/read_struct") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t base = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        const JsonVal* fields = jbody.get("fields");
        if (!fields || fields->type != JsonVal::Array) {
            resp.status = 400;
            resp.body = err_resp("E_INVALID_ARG", "fields array required");
            return resp;
        }
        std::string obj = "{";
        for (size_t i = 0; i < fields->aval.size(); ++i) {
            if (i) obj += ",";
            const auto& f = fields->aval[i];
            std::string name = f.str("name", "f" + std::to_string(i));
            std::string type = f.str("type", "u32");
            uint64_t off = f.u64("offset", 0);
            uint8_t buf[64]{};
            size_t len = (type == "u8" || type == "i8") ? 1 : (type == "u16" || type == "i16") ? 2 :
                         (type == "u32" || type == "i32" || type == "f32") ? 4 :
                         (type == "cstr") ? static_cast<size_t>(std::min<uint64_t>(f.u64("len", 32), 63)) : 8;
            std::string err;
            MemEngine::instance().read_mem(pid, base + off, buf, len, err);
            obj += json_str(name) + ":";
            if (type == "f32") { float v; memcpy(&v, buf, 4); obj += std::to_string(v); }
            else if (type == "f64") { double v; memcpy(&v, buf, 8); obj += std::to_string(v); }
            else if (type == "ptr" || type == "u64") { uint64_t v; memcpy(&v, buf, 8); obj += json_str(hex_u64(v)); }
            else if (type == "i32") { int32_t v; memcpy(&v, buf, 4); obj += std::to_string(v); }
            else if (type == "u32") { uint32_t v; memcpy(&v, buf, 4); obj += std::to_string(v); }
            else if (type == "cstr") { buf[len] = '\0'; obj += json_str(reinterpret_cast<const char*>(buf)); }
            else { obj += json_str(hex_encode(buf, len)); }
        }
        obj += "}";
        resp.body = ok_resp("{\"base\":" + json_str(hex_u64(base)) + ",\"fields\":" + obj + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/mem/window") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        size_t len = static_cast<size_t>(std::min<uint64_t>(jbody.u64("len", 256), 4096));
        std::vector<uint8_t> buf(len);
        std::string err;
        if (!MemEngine::instance().read_mem(pid, addr, buf.data(), len, err)) {
            resp.body = err_resp("E_MEM_READ", err);
            return resp;
        }
        std::string lines;
        for (size_t i = 0; i < len; i += 16) {
            char hdr[32];
            snprintf(hdr, sizeof(hdr), "%016llx: ", static_cast<unsigned long long>(addr + i));
            lines += hdr;
            size_t n = std::min<size_t>(16, len - i);
            lines += hex_encode(buf.data() + i, n) + "  ";
            for (size_t j = 0; j < n; ++j) {
                char c = static_cast<char>(buf[i + j]);
                lines.push_back((c >= 32 && c < 127) ? c : '.');
            }
            lines.push_back('\n');
        }
        resp.body = ok_resp("{\"addr\":" + json_str(hex_u64(addr)) + ",\"dump\":" + json_str(lines) + "}");
        return resp;
    }

    if (req.path == "/mem/freeze") {
        if (req.method == "GET") {
            auto list = MemEngine::instance().list_freezes();
            std::string arr = "[";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i) arr += ",";
                arr += "{\"id\":" + std::to_string(list[i].id) + ",\"pid\":" + std::to_string(list[i].pid) +
                       ",\"addr\":" + json_str(hex_u64(list[i].addr)) +
                       ",\"hex\":" + json_str(hex_encode(list[i].bytes.data(), list[i].bytes.size())) + "}";
            }
            arr += "]";
            resp.body = ok_resp("{\"freezes\":" + arr + "}");
            return resp;
        }
        if (req.method == "POST") {
            pid_t pid = resolve_pid_arg(jbody, req);
            uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
            std::vector<uint8_t> bytes;
            hex_decode(jbody.str("hex", ""), bytes);
            std::string ec, eh;
            uint64_t id = MemEngine::instance().add_freeze(pid, addr, bytes, ec, eh);
            if (!id) {
                resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
                resp.body = err_resp(ec, eh);
                return resp;
            }
            resp.body = ok_resp("{\"id\":" + std::to_string(id) + "}");
            return resp;
        }
        if (req.method == "DELETE") {
            uint64_t id = req.params.count("id") ? strtoull(req.params.at("id").c_str(), nullptr, 10) : jbody.u64("id", 0);
            bool ok = MemEngine::instance().remove_freeze(id);
            resp.body = ok ? ok_resp("{\"removed\":" + std::to_string(id) + "}") : err_resp("E_NOT_FOUND", "Freeze ID not found");
            return resp;
        }
    }
    if (req.method == "POST" && req.path == "/mem/freeze/clear") {
        MemEngine::instance().clear_freezes(-1);
        resp.body = ok_resp("{\"cleared\":true}");
        return resp;
    }

    if (req.method == "GET" && req.path == "/mem/dump_eboot") {
        pid_t pid = resolve_pid_arg(jbody, req);
        const uint64_t kMaxRest = 128ULL * 1024 * 1024;
        uint64_t base = 0, size = 0;
        std::string err, img;
        bool ok = MemEngine::instance().dump_eboot(pid, base, size, nullptr, err);
        if (ok && size > kMaxRest) {
            resp.status = 413;
            resp.body = err_resp("E_TOO_LARGE", "Image is " + std::to_string(size) +
                                 " bytes: use DUMP_EBOOT on the binary stream (:9501)");
            return resp;
        }
        if (ok) {
            ok = MemEngine::instance().dump_eboot(pid, base, size, [&img](const uint8_t* d, size_t n) {
                img.append(reinterpret_cast<const char*>(d), n);
                return true;
            }, err);
        }
        if (!ok) {
            resp.status = 500;
            resp.body = err_resp("E_DUMP_FAILED", err);
            return resp;
        }
        resp.content_type = "application/octet-stream";
        resp.body = std::move(img);
        return resp;
    }

    // === SCANNER ===
    if (req.method == "POST" && req.path == "/scan/aob") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string aob = jbody.str("pattern", "");
        std::vector<uint8_t> pat, mask;
        size_t i = 0;
        while (i < aob.size()) {
            while (i < aob.size() && isspace(static_cast<unsigned char>(aob[i]))) ++i;
            if (i >= aob.size()) break;
            size_t j = i;
            while (j < aob.size() && !isspace(static_cast<unsigned char>(aob[j]))) ++j;
            std::string tok = aob.substr(i, j - i);
            if (tok == "?" || tok == "??") { pat.push_back(0); mask.push_back(0); }
            else if (tok.size() == 2) {
                pat.push_back(static_cast<uint8_t>((hex_nibble(tok[0]) << 4) | hex_nibble(tok[1])));
                mask.push_back(1);
            }
            i = j;
        }
        std::vector<ScanResult> res;
        std::string err;
        size_t max_r = static_cast<size_t>(jbody.i64("max_results", 64));
        MemEngine::set_scan_range(jbody.u64("start", 0), jbody.u64("end", 0));
        MemEngine::set_scan_include_image(jbody.boolean("include_image", false));
        bool scan_done = MemEngine::instance().scan_exact(pid, pat, mask, max_r, true, res, err, jbody.boolean("include_device", false));
        MemEngine::set_scan_range(0, 0);
        if (!scan_done) {
            resp.body = err_resp("E_SCAN_FAILED", err);
            return resp;
        }
        std::string arr = "[";
        for (size_t k = 0; k < res.size(); ++k) {
            if (k) arr += ",";
            arr += "{\"addr\":" + json_str(hex_u64(res[k].addr)) + ",\"rva\":" + json_str(hex_u64(res[k].rva)) + "}";
        }
        arr += "]";
        uint64_t skipped = MemEngine::scan_skipped_image_bytes();
        resp.body = ok_resp("{\"count\":" + std::to_string(res.size()) + ",\"matches\":" + arr +
                            (skipped ? ",\"skipped_image_mb\":" + std::to_string(skipped >> 20) +
                                       ",\"note\":\"large executable image not scanned live; pass start/end to scan a window, or include_image=true to accept the risk\""
                                     : std::string()) + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/scan/value") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::vector<ScanResult> res;
        std::string err;
        size_t max_r = static_cast<size_t>(jbody.i64("max_results", 100));
        if (!MemEngine::instance().scan_value(pid, jbody.str("mode", "exact"), jbody.str("type", "u32"),
                                              jbody.str("value", "0"), jbody.str("value_max", "0"),
                                              max_r, res, err, jbody.boolean("include_device", false),
                                              static_cast<uint64_t>(std::max<int64_t>(0, jbody.i64("snapshot_cap_mb", 0))) << 20)) {
            resp.body = err_resp("E_SCAN_FAILED", err);
            return resp;
        }
        std::string arr = "[";
        size_t show = std::min<size_t>(res.size(), 64);
        for (size_t k = 0; k < show; ++k) {
            if (k) arr += ",";
            arr += "{\"addr\":" + json_str(hex_u64(res[k].addr)) + ",\"rva\":" + json_str(hex_u64(res[k].rva)) +
                   ",\"hex\":" + json_str(hex_encode(res[k].value.data(), res[k].value.size())) + "}";
        }
        arr += "]";
        const ScanStats st = MemEngine::instance().scan_last_stats();
        resp.body = ok_resp("{\"total_cached\":" + std::to_string(MemEngine::instance().scan_cached_count()) +
                            ",\"truncated\":" + (st.truncated ? "true" : "false") +
                            ",\"engine\":" + json_str(st.engine) +
                            ",\"scanned_bytes\":" + std::to_string(st.scanned_bytes) +
                            ",\"scannable_bytes\":" + std::to_string(st.scannable_bytes) +
                            ",\"cap_bytes\":" + std::to_string(st.cap_bytes) +
                            ",\"matches\":" + arr + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/scan/reset") {
        MemEngine::instance().scan_reset();
        resp.body = ok_resp("{\"reset\":true}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/scan/pointers") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t target = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        std::string out_j, err;
        if (!MemEngine::instance().scan_pointers_json(
                pid, target, jbody.u64("max_offset", 0x1000),
                static_cast<size_t>(jbody.u64("max_results", 64)), out_j, err)) {
            resp.body = err_resp("E_SCAN_FAILED", err);
            return resp;
        }
        resp.body = ok_resp(out_j);
        return resp;
    }

    // === INLINE HOOK MANAGER ===
    if (req.method == "POST" && req.path == "/hook/install") {
        pid_t pid = resolve_pid_arg(jbody, req);
        HookEntry he;
        std::string ec, eh;
        if (!MemEngine::instance().install_hook(
                pid, jbody.str("name", ""), jbody.u64("addr", 0), jbody.boolean("is_rva", true),
                jbody.str("mode", "detour"), jbody.u64("detour", jbody.u64("value", 0)),
                jbody.f64("float_val", 0.0), he, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 400;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(he.id) + ",\"name\":" + json_str(he.name) +
                            ",\"mode\":" + json_str(he.mode) +
                            ",\"target\":" + json_str(hex_u64(he.target_addr)) +
                            ",\"trampoline\":" + json_str(hex_u64(he.trampoline_addr)) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/hook/remove") {
        std::string ec, eh;
        if (!MemEngine::instance().remove_hook(jbody.u64("id", 0), ec, eh)) {
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"removed\":true}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/hook/list") {
        auto list = MemEngine::instance().list_hooks();
        std::string arr = "[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(list[i].id) + ",\"name\":" + json_str(list[i].name) +
                   ",\"mode\":" + json_str(list[i].mode) +
                   ",\"target\":" + json_str(hex_u64(list[i].target_addr)) +
                   ",\"trampoline\":" + json_str(hex_u64(list[i].trampoline_addr)) +
                   ",\"active\":" + (list[i].active ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"hooks\":" + arr + "}");
        return resp;
    }

    // === DEBUGGER CONTROLS (PAUSE / RESUME / REGS / STEP) ===
    if (req.method == "POST" && req.path == "/debug/pause") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string ec, eh;
        if (!MemEngine::instance().debug_pause(pid, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"paused\":true,\"pid\":" + std::to_string(pid) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/debug/resume") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string ec, eh;
        if (!MemEngine::instance().debug_resume(pid, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"resumed\":true,\"pid\":" + std::to_string(pid) + "}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/debug/regs") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_regs_json(pid, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp(out_j);
        return resp;
    }
    if (req.method == "POST" && req.path == "/debug/step") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_step_json(pid, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp(out_j);
        return resp;
    }
    if (req.method == "GET" && req.path == "/debug/threads") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_threads_json(pid, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp(out_j);
        return resp;
    }
    if (req.method == "GET" && req.path == "/debug/backtrace") {
        pid_t pid = resolve_pid_arg(jbody, req);
        int32_t lwpid = req.params.count("lwpid") ? atoi(req.params.at("lwpid").c_str()) : 0;
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_backtrace_json(pid, lwpid, 16, out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp(out_j);
        return resp;
    }
    if (req.method == "POST" && req.path == "/debug/bp") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string out_j, ec, eh;
        if (!MemEngine::instance().debug_sw_breakpoint(
                pid, jbody.u64("addr", 0), jbody.boolean("is_rva", true),
                static_cast<uint32_t>(jbody.i64("timeout_ms", 4000)), out_j, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp(out_j);
        return resp;
    }
    if (req.method == "GET" && req.path == "/proc/files") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string files = MemEngine::instance().list_open_files_json(pid);
        if (files.empty()) {
            resp.body = err_resp("E_UNSUPPORTED", "Could not read the process file table");
            return resp;
        }
        resp.body = ok_resp("{\"pid\":" + std::to_string(pid) + ",\"files\":" + files + "}");
        return resp;
    }

    // === WATCHPOINTS ===
    if (req.method == "POST" && req.path == "/watchpoint/set") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        std::vector<WatchpointHit> hits;
        std::string ec, eh;
        if (!MemEngine::instance().set_watchpoint(pid, addr, static_cast<int>(jbody.i64("size", 4)),
                                                  jbody.str("access", "write"),
                                                  static_cast<uint32_t>(jbody.i64("timeout_ms", 4000)),
                                                  hits, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        std::string arr = "[";
        for (size_t i = 0; i < hits.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"lwpid\":" + std::to_string(hits[i].lwpid) +
                   ",\"rip\":" + json_str(hex_u64(hits[i].rip)) +
                   ",\"rva\":" + json_str(hex_u64(hits[i].rva)) +
                   ",\"insn_hex\":" + json_str(hits[i].insn_hex) +
                   ",\"rax\":" + json_str(hex_u64(hits[i].rax)) +
                   ",\"rdi\":" + json_str(hex_u64(hits[i].rdi)) +
                   ",\"rsi\":" + json_str(hex_u64(hits[i].rsi)) +
                   ",\"rdx\":" + json_str(hex_u64(hits[i].rdx)) +
                   ",\"xmm_f32\":[";
            for (int xi = 0; xi < 8; ++xi) {
                if (xi) arr += ",";
                char fb[24];
                snprintf(fb, sizeof(fb), "%.4f", hits[i].xmm_f32[xi]);
                arr += fb;
            }
            arr += "]}";
        }
        arr += "]";
        resp.body = ok_resp("{\"cleaned_dr\":true,\"hits\":" + arr + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/watchpoint/clear") {
        pid_t pid = resolve_pid_arg(jbody, req);
        bool ok = MemEngine::instance().clear_all_watchpoints(pid);
        resp.body = ok_resp("{\"cleared\":" + std::string(ok ? "true" : "false") + "}");
        return resp;
    }

    // === PRIVATE TRAMPOLINE CAVE & REMOTE CALL ===
    if (req.method == "POST" && req.path == "/exec/alloc_cave") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t addr = 0;
        std::string ec, eh;
        if (!MemEngine::instance().alloc_private_trampoline(pid, static_cast<size_t>(jbody.u64("size", 16384)), addr, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"addr\":" + json_str(hex_u64(addr)) + ",\"private_trampoline\":true}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/exec/call") {
        pid_t pid = resolve_pid_arg(jbody, req);
        uint64_t fn = MemEngine::instance().resolve_addr(pid, jbody.u64("addr", 0), jbody.boolean("is_rva", false));
        uint64_t args[6]{};
        if (const JsonVal* a = jbody.get("args"); a && a->type == JsonVal::Array) {
            for (size_t i = 0; i < std::min<size_t>(6, a->aval.size()); ++i) {
                args[i] = static_cast<uint64_t>(a->aval[i].ival);
            }
        }
        uint64_t ret = 0;
        std::string ec, eh;
        if (!MemEngine::instance().remote_call(pid, fn, args, ret, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"ret\":" + json_str(hex_u64(ret)) + "}");
        return resp;
    }

    if (req.method == "GET" && req.path == "/exec/log") {
        auto logs = MemEngine::instance().get_call_log(64);
        std::string arr = "[";
        for (size_t i = 0; i < logs.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"ts_ms\":" + std::to_string(logs[i].ts_ms) + ",\"pid\":" + std::to_string(logs[i].pid) +
                   ",\"fn\":" + json_str(hex_u64(logs[i].fn_addr)) + ",\"ret\":" + json_str(hex_u64(logs[i].ret)) +
                   ",\"ok\":" + (logs[i].ok ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"calls\":" + arr + "}");
        return resp;
    }

    // === SPRX INJECTOR ===
    if (req.method == "POST" && req.path == "/sprx/inject") {
        pid_t pid = resolve_pid_arg(jbody, req);
        InjectedModule mod;
        std::string ec, eh;
        if (!Injector::instance().inject_sprx(pid, jbody.str("path", ""), jbody.boolean("manual_map", false), mod, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED" || ec == "E_PATH_FORBIDDEN") ? 403 : 500;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(mod.id) + ",\"method\":" + json_str(mod.method) +
                            ",\"handle\":" + std::to_string(mod.handle) +
                            ",\"base\":" + json_str(hex_u64(mod.base_addr)) +
                            ",\"healthy_500ms\":" + (mod.healthy_500ms ? "true" : "false") + "}");
        return resp;
    }

    if (req.method == "GET" && req.path == "/sprx/list") {
        auto mods = Injector::instance().list_injected();
        std::string arr = "[";
        for (size_t i = 0; i < mods.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(mods[i].id) + ",\"path\":" + json_str(mods[i].path) +
                   ",\"method\":" + json_str(mods[i].method) + ",\"healthy_3000ms\":" +
                   (mods[i].healthy_3000ms ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"modules\":" + arr + "}");
        return resp;
    }

    // === PATCH ENGINE ===
    if (req.method == "POST" && (req.path == "/patch/apply" || req.path == "/patch/probe")) {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::vector<uint8_t> orig_b, new_b;
        hex_decode(jbody.str("orig_hex", ""), orig_b);
        hex_decode(jbody.str("new_hex", ""), new_b);
        uint32_t probe_ms = (req.path == "/patch/probe") ? static_cast<uint32_t>(jbody.i64("probe_ms", 3000))
                                                         : static_cast<uint32_t>(jbody.i64("probe_ms", 0));
        PatchEntry pe;
        std::string ec, eh;
        if (!Injector::instance().apply_patch(pid, jbody.str("name", ""), jbody.u64("addr", 0),
                                              jbody.boolean("is_rva", true), orig_b, new_b,
                                              jbody.str("aob_fallback", ""), probe_ms, pe, ec, eh)) {
            resp.status = (ec == "E_SYS_PROC_LOCKED") ? 403 : 400;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(pe.id) + ",\"addr\":" + json_str(hex_u64(pe.addr)) +
                            ",\"is_probe\":" + (pe.is_probe ? "true" : "false") + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/patch/rollback") {
        std::string ec, eh;
        if (!Injector::instance().rollback_patch(jbody.u64("id", 0), ec, eh)) {
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"rolled_back\":true}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/patch/rollback_all") {
        size_t n = Injector::instance().rollback_all(-1);
        resp.body = ok_resp("{\"rolled_back_count\":" + std::to_string(n) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/patch/clear_cache") {
        Injector::instance().clear_patch_cache();
        resp.body = ok_resp("{\"cleared\":true}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/patch/list") {
        auto list = Injector::instance().list_patches();
        std::string arr = "[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i) arr += ",";
            arr += "{\"id\":" + std::to_string(list[i].id) + ",\"name\":" + json_str(list[i].name) +
                   ",\"addr\":" + json_str(hex_u64(list[i].addr)) + ",\"active\":" + (list[i].active ? "true" : "false") + "}";
        }
        arr += "]";
        resp.body = ok_resp("{\"patches\":" + arr + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/patch/load_xml") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::vector<std::string> names;
        const JsonVal* nv = jbody.get("names");
        bool have_names = nv && nv->type == JsonVal::Array;
        if (have_names) for (const auto& e : nv->aval) if (e.type == JsonVal::String) names.push_back(e.sval);
        std::string tid = jbody.str("title_id", "");
        if (tid.empty()) { ProcInfo g; if (MemEngine::instance().get_process_info(pid, g)) tid = g.title_id; }
        size_t applied = 0;
        std::string report, ec, eh;
        if (!Injector::instance().load_xml_prospero(pid, tid, have_names ? &names : nullptr, applied, report, ec, eh)) {
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp(report);
        return resp;
    }
    if (req.method == "GET" && req.path == "/patch/xml_list") {
        pid_t pid = resolve_pid_arg(jbody, req);
        std::string tid = req.params.count("title_id") ? req.params.at("title_id") : "";
        ProcInfo g;
        std::string ver;
        if (MemEngine::instance().get_process_info(pid, g)) { ver = g.app_ver; if (tid.empty()) tid = g.title_id; }
        if (req.params.count("app_ver")) ver = req.params.at("app_ver");
        resp.body = ok_resp(Injector::instance().xml_list_json(tid, ver));
        return resp;
    }
    if (req.method == "POST" && req.path == "/patch/xml_enable") {
        std::string err;
        if (!Injector::instance().xml_set_enabled(jbody.str("title_id", ""), jbody.str("name", ""),
                                                  jbody.boolean("enabled", true), err)) {
            resp.body = err_resp("E_INVALID_ARG", err);
            return resp;
        }
        resp.body = ok_resp("{\"saved\":true}");
        return resp;
    }

    // === VFS & SAVE ===
    if (req.method == "POST" && req.path == "/vfs/add") {
        std::string ec, eh;
        uint64_t id = VfsSaveManager::instance().add_redirect(
            jbody.str("title_id", ""), jbody.str("orig_path", ""), jbody.str("target_path", ""), ec, eh);
        if (!id) {
            resp.status = (ec == "E_PATH_FORBIDDEN") ? 403 : 400;
            resp.body = err_resp(ec, eh);
            return resp;
        }
        resp.body = ok_resp("{\"id\":" + std::to_string(id) + "}");
        return resp;
    }
    if (req.method == "DELETE" && req.path == "/vfs/remove") {
        uint64_t id = req.params.count("id") ? strtoull(req.params.at("id").c_str(), nullptr, 10) : jbody.u64("id", 0);
        bool ok = VfsSaveManager::instance().remove_redirect(id);
        resp.body = ok ? ok_resp("{\"removed\":" + std::to_string(id) + "}") : err_resp("E_NOT_FOUND", "VFS ID not found");
        return resp;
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
        return resp;
    }

    if (req.method == "POST" && req.path == "/save/backup") {
        std::string dir, err;
        bool ok = VfsSaveManager::instance().backup_save(jbody.str("title_id", ""), dir, err);
        resp.body = ok ? ok_resp("{\"backup_dir\":" + json_str(dir) + "}") : err_resp("E_SAVE_BACKUP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/save/restore") {
        std::string err;
        bool ok = VfsSaveManager::instance().restore_save(jbody.str("title_id", ""), jbody.str("snapshot", ""), err);
        resp.body = ok ? ok_resp("{\"restored\":true}") : err_resp("E_SAVE_RESTORE", err);
        return resp;
    }
    if (req.method == "GET" && req.path == "/save/list") {
        std::string tid = req.params.count("title_id") ? req.params.at("title_id") : "";
        auto snaps = VfsSaveManager::instance().list_backups(tid);
        std::string arr = "[";
        for (size_t i = 0; i < snaps.size(); ++i) { if (i) arr += ","; arr += json_str(snaps[i]); }
        arr += "]";
        resp.body = ok_resp("{\"snapshots\":" + arr + "}");
        return resp;
    }

    // === CONSOLE IO / PAD / CAPTURE / PERF / OVERLAY ===
    if (req.method == "POST" && req.path == "/console/kill") {
        std::string err;
        bool ok = ConsoleIO::instance().kill_game(static_cast<pid_t>(jbody.i64("pid", -1)), err);
        resp.body = ok ? ok_resp("{\"killed\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/launch") {
        std::string err;
        bool ok = ConsoleIO::instance().launch_game(jbody.str("title_id", ""), err);
        resp.body = ok ? ok_resp("{\"launched\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/restart") {
        std::string err;
        bool ok = ConsoleIO::instance().restart_game(err);
        resp.body = ok ? ok_resp("{\"restarted\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/reboot") {
        std::string err;
        bool ok = ConsoleIO::instance().reboot_console(err);
        resp.body = ok ? ok_resp("{\"rebooting\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/shutdown") {
        std::string err;
        bool ok = ConsoleIO::instance().shutdown_console(err);
        resp.body = ok ? ok_resp("{\"shutting_down\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/suspend") {
        std::string err;
        bool ok = ConsoleIO::instance().suspend_game(static_cast<pid_t>(jbody.i64("pid", -1)), err);
        resp.body = ok ? ok_resp("{\"suspended\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/resume") {
        std::string err;
        bool ok = ConsoleIO::instance().resume_game(static_cast<pid_t>(jbody.i64("pid", -1)), err);
        resp.body = ok ? ok_resp("{\"resumed\":true}") : err_resp("E_CONSOLE_OP", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/console/toast") {
        std::string msg = jbody.str("msg", "");
        if (!msg.empty()) notify_toast(msg);
        resp.body = ok_resp("{\"sent\":true}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/daemon/creds") {
        pid_t me = getpid();
        uint8_t caps[16] = {0};
        kernel_get_ucred_caps(me, caps);
        resp.body = ok_resp("{\"authid\":" + json_str(hex_u64(kernel_get_ucred_authid(me))) +
                            ",\"caps\":" + json_str(hex_encode(caps, 16)) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/daemon/exit") {
        // Used by a freshly loaded daemon to take over the ports from the previous instance.
        resp.body = ok_resp("{\"exiting\":true}");
        kill(getpid(), SIGTERM);
        return resp;
    }
    if (req.method == "GET" && req.path == "/ftp/progress") {
        resp.body = ok_resp(FtpServer::instance().progress_json());
        return resp;
    }
    if (req.method == "GET" && req.path == "/apps/list") {
        resp.body = ok_resp("{\"apps\":" + ConsoleIO::instance().list_installed_apps_json() + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/pkg/install") {
        std::string err;
        bool ok = ConsoleIO::instance().install_pkg(jbody.str("path", ""), err, jbody.str("ex_uri", ""), jbody.str("content_id", ""));
        resp.body = ok ? ok_resp("{\"installing\":true}") : err_resp("E_PKG_INSTALL", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/pkg/install_dir") {
        std::string err;
        bool ok = ConsoleIO::instance().install_title_dir(jbody.str("title_id", ""), jbody.str("base_dir", "/user/app/"), err);
        resp.body = ok ? ok_resp("{\"installed\":true}") : err_resp("E_PKG_INSTALL", err);
        return resp;
    }
    if (req.method == "POST" && req.path == "/payload/send") {
        uint16_t used_port = 0;
        std::string err;
        bool ok = ConsoleIO::instance().send_local_payload(
            jbody.str("path", ""), static_cast<uint16_t>(jbody.i64("port", 0)), used_port, err);
        resp.body = ok ? ok_resp("{\"sent\":true,\"port\":" + std::to_string(used_port) + "}")
                       : err_resp("E_PAYLOAD_SEND", err);
        return resp;
    }
    if (req.method == "GET" && req.path == "/console/storage") {
        resp.body = ok_resp(ConsoleIO::instance().get_storage_json());
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/open") {
        std::string det;
        bool ok = ConsoleIO::instance().init_virtual_pad(det);
        resp.body = ok_resp("{\"opened\":" + std::string(ok ? "true" : "false") +
                            ",\"detail\":" + json_str(det) +
                            ",\"vpad\":" + ConsoleIO::instance().vpad_status_json() + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/diag") {
        resp.body = ok_resp(ConsoleIO::instance().pad_diag_json(static_cast<int>(jbody.i64("seconds", 10)),
                                                              jbody.boolean("add", true),
                                                              static_cast<int32_t>(jbody.i64("insert_handle", 0)),
                                                              static_cast<uint32_t>(jbody.u64("buttons", 0)),
                                                              static_cast<int>(jbody.i64("hold_ms", 150))));
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/close") {
        ConsoleIO::instance().close_virtual_pad();
        resp.body = ok_resp("{\"closed\":true}");
        return resp;
    }
    if (req.method == "GET" && req.path == "/pad/status") {
        resp.body = ok_resp(ConsoleIO::instance().vpad_status_json());
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/bind") {
        std::string det;
        bool ok = ConsoleIO::instance().bind_virtual_pad(
            jbody.u64("device_id", 0), static_cast<int32_t>(jbody.i64("user_id", -1)), det);
        resp.body = ok ? ok_resp("{\"bound\":true,\"detail\":" + json_str(det) + "}")
                       : err_resp("E_VPAD_BIND", det);
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/evict") {
        std::string det;
        bool ok = ConsoleIO::instance().evict_pad_device(jbody.u64("device_id", 0), det);
        resp.body = ok ? ok_resp("{\"evicted\":true,\"detail\":" + json_str(det) + "}")
                       : err_resp("E_VPAD_EVICT", det);
        return resp;
    }
    if (req.method == "GET" && req.path == "/console/crash") {
        auto c = ConsoleIO::instance().last_crash();
        resp.body = ok_resp("{\"has_crash\":" + std::string(c.has_crash ? "true" : "false") +
                            ",\"proc_name\":" + json_str(c.proc_name) +
                            ",\"title_id\":" + json_str(c.title_id) +
                            ",\"fault_rip\":" + json_str(hex_u64(c.fault_rip)) +
                            ",\"fault_rva\":" + json_str(hex_u64(c.fault_rva)) +
                            ",\"registers\":" + json_str(c.registers) +
                            ",\"report_path\":" + json_str(c.report_path) +
                            ",\"crash_dir_ready\":" + std::string(ConsoleIO::instance().crash_dir_ready() ? "true" : "false") +
                            ",\"klog_excerpt\":" + json_str(c.klog_excerpt) + "}");
        return resp;
    }

    if (req.method == "POST" && (req.path == "/pad/inject" || req.path == "/pad/combo")) {
        PadState ps;
        ps.buttons = static_cast<uint32_t>(jbody.u64("buttons", 0));
        ps.lx = static_cast<uint8_t>(jbody.i64("lx", 128));
        ps.ly = static_cast<uint8_t>(jbody.i64("ly", 128));
        ps.rx = static_cast<uint8_t>(jbody.i64("rx", 128));
        ps.ry = static_cast<uint8_t>(jbody.i64("ry", 128));
        ps.l2 = static_cast<uint8_t>(jbody.i64("l2", 0));
        ps.r2 = static_cast<uint8_t>(jbody.i64("r2", 0));
        ps.hold_ms = static_cast<uint32_t>(jbody.i64("hold_ms", 100));
        int32_t uid = static_cast<int32_t>(jbody.i64("user_id", SafetyGuard::instance().config().default_user_id));
        std::string err;
        ConsoleIO::instance().inject_pad(ps, uid, err);
        if (req.path == "/pad/combo") {
            uint32_t delay = static_cast<uint32_t>(std::min<int64_t>(jbody.i64("delay_ms", 200), 5000));
            if (delay) usleep(delay * 1000);
            std::string extra = "\"injected\":true";
            if (jbody.has("read_addr")) {
                pid_t pid = resolve_pid_arg(jbody, req);
                uint64_t raddr = MemEngine::instance().resolve_addr(pid, jbody.u64("read_addr", 0), jbody.boolean("is_rva", false));
                size_t rlen = static_cast<size_t>(std::min<uint64_t>(jbody.u64("read_len", 8), 256));
                std::vector<uint8_t> rbuf(rlen);
                std::string rerr;
                if (MemEngine::instance().read_mem(pid, raddr, rbuf.data(), rlen, rerr)) {
                    extra += ",\"read_hex\":" + json_str(hex_encode(rbuf.data(), rlen));
                }
            }
            if (jbody.boolean("capture", false)) {
                CaptureResult cr;
                std::string cerr;
                ConsoleIO::instance().capture_screen(true, 0, 0, 0, 0, cr, cerr);
                extra += ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash));
            }
            resp.body = ok_resp("{" + extra + "}");
            return resp;
        }
        resp.body = ok_resp("{\"injected\":true,\"vpad\":" + ConsoleIO::instance().vpad_status_json() + "}");
        return resp;
    }

    if (req.method == "POST" && req.path == "/pad/record/start") {
        ConsoleIO::instance().start_pad_record();
        resp.body = ok_resp("{\"recording\":true}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/record/stop") {
        auto evs = ConsoleIO::instance().stop_pad_record();
        resp.body = ok_resp("{\"recording\":false,\"events_recorded\":" + std::to_string(evs.size()) + "}");
        return resp;
    }
    if (req.method == "POST" && req.path == "/pad/replay") {
        std::vector<PadMacroEvent> evs;
        if (const JsonVal* arr = jbody.get("events"); arr && arr->type == JsonVal::Array) {
            for (const auto& e : arr->aval) {
                PadMacroEvent ev;
                ev.delay_ms = e.u64("delay_ms", 0);
                ev.state.buttons = static_cast<uint32_t>(e.u64("buttons", 0));
                evs.push_back(ev);
            }
        }
        std::string err;
        ConsoleIO::instance().replay_pad_macro(evs, static_cast<int32_t>(jbody.i64("user_id", -1)), err);
        resp.body = ok_resp("{\"replayed\":" + std::to_string(evs.size()) + "}");
        return resp;
    }

    if (req.method == "GET" && req.path == "/capture") {
        bool hash_only = req.params.count("hash_only") && req.params.at("hash_only") == "1";
        bool trigger   = req.params.count("trigger") && req.params.at("trigger") == "1";
        int cx = req.params.count("x") ? atoi(req.params.at("x").c_str()) : 0;
        int cy = req.params.count("y") ? atoi(req.params.at("y").c_str()) : 0;
        int cw = req.params.count("w") ? atoi(req.params.at("w").c_str()) : 0;
        int ch = req.params.count("h") ? atoi(req.params.at("h").c_str()) : 0;
        CaptureResult cr;
        std::string err;
        bool ok = ConsoleIO::instance().capture_screen(hash_only, cx, cy, cw, ch, cr, err, trigger);
        if (!ok) {
            resp.body = ok_resp("{\"available\":false,\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) + "}", err);
            return resp;
        }
        std::string data = "{\"available\":true,\"format\":" + json_str(cr.format) +
                           ",\"path\":" + json_str(cr.path) +
                           ",\"fresh\":" + (cr.fresh ? "true" : "false") +
                           ",\"age_s\":" + std::to_string(cr.age_s) +
                           ",\"frame_hash\":" + json_str(hex_u64(cr.frame_hash)) +
                           ",\"crop\":{\"x\":" + std::to_string(cx) + ",\"y\":" + std::to_string(cy) +
                           ",\"w\":" + std::to_string(cw) + ",\"h\":" + std::to_string(ch) + "}";
        if (!hash_only) {
            data += ",\"b64\":" + json_str(base64_encode(cr.bytes.data(), cr.bytes.size()));
        }
        data += "}";
        resp.body = ok_resp(data);
        return resp;
    }

    if (req.method == "GET" && req.path == "/capture/live") {
        bool trigger = !(req.params.count("trigger") && req.params.at("trigger") == "0");
        CaptureResult cr;
        std::string err;
        if (!ConsoleIO::instance().capture_screen(false, 0, 0, 0, 0, cr, err, trigger)) {
            resp.status = 404;
            resp.body = err_resp("E_NO_CAPTURE", err);
            return resp;
        }
        if (cr.format == "png") resp.content_type = "image/png";
        else if (cr.format == "jpg") resp.content_type = "image/jpeg";
        else resp.content_type = "image/vnd.ms-photo";
        resp.body.assign(reinterpret_cast<const char*>(cr.bytes.data()), cr.bytes.size());
        return resp;
    }

    if (req.method == "GET" && req.path == "/perf") {
        auto t = ConsoleIO::instance().get_telemetry();
        resp.body = ok_resp("{\"soc_temp_c\":" + std::to_string(t.soc_temp_c) +
                            ",\"cpu_temp_c\":" + std::to_string(t.cpu_temp_c) +
                            ",\"cpu_freq_mhz\":" + std::to_string(t.cpu_freq_mhz) +
                            ",\"game_rss_bytes\":" + std::to_string(t.game_rss_bytes) +
                            ",\"fw_version\":" + json_str(hex_u64(t.fw_version)) + "}");
        return resp;
    }

    if (req.path == "/overlay") {
        if (req.method == "POST") {
            ConsoleIO::instance().set_overlay(jbody.boolean("enabled", true), jbody.str("text", ""),
                                              static_cast<int>(jbody.i64("x", 32)), static_cast<int>(jbody.i64("y", 32)));
        }
        resp.body = ok_resp(ConsoleIO::instance().get_overlay_json());
        return resp;
    }

    // === SELF-TEST ===
    if (req.path == "/selftest/run") {
        resp.body = ok_resp(SelfTest::run_all_json());
        return resp;
    }

    resp.status = 404;
    resp.body = err_resp("E_NOT_FOUND", "Unknown endpoint: " + req.method + " " + req.path);
    return resp;
}

// Raw TCP Binary Stream Protocol (port 9501). The first line must be "AUTH <key>".
// Commands: DUMP_EBOOT [pid]\n | READ_MEM <pid> <hex_addr> <len>\n | CAPTURE\n | CAPTURE_LIVE\n | QUIT\n
// A wrong or missing key closes the connection.
// Response: 8-byte little-endian uint64 length prefix + raw binary payload
void NetServer::handle_bin_client(int fd) {
    struct timeval tv{15, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    auto read_line = [&](std::string& out) -> bool {
        out.clear();
        char c;
        while (out.size() < 512) {
            ssize_t n = recv(fd, &c, 1, 0);
            if (n <= 0) return false;
            if (c == '\n') return true;
            if (c != '\r') out.push_back(c);
        }
        return false;
    };

    std::string cmd_line;
    bool authed = false;
    while (read_line(cmd_line)) {
        if (cmd_line == "QUIT") break;
        if (!authed) {
            if (cmd_line.compare(0, 5, "AUTH ") != 0 || !SafetyGuard::instance().check_api_key(cmd_line.substr(5), peer_address(fd))) break;
            authed = true;
        }
        if (cmd_line.compare(0, 4, "AUTH") == 0) {
            const char* ok_msg = "OK\n";
            send_all(fd, ok_msg, strlen(ok_msg));
            continue;
        }
        if (cmd_line.compare(0, 10, "DUMP_EBOOT") == 0) {
            pid_t pid = -1;
            if (cmd_line.size() > 11) pid = static_cast<pid_t>(atoi(cmd_line.c_str() + 11));
            if (pid <= 0) {
                ProcInfo g;
                if (MemEngine::instance().get_active_game(g)) pid = g.pid;
            }
            uint64_t base = 0, size = 0;
            std::string err;
            if (!MemEngine::instance().dump_eboot(pid, base, size, nullptr, err)) {
                uint64_t zero = 0;
                send_all(fd, &zero, sizeof(zero));
            } else {
                send_all(fd, &size, sizeof(size));
                if (!MemEngine::instance().dump_eboot(pid, base, size, [fd](const uint8_t* d, size_t n) {
                        return send_all(fd, d, n);
                    }, err)) {
                    break;  // a short stream must not look like a finished one
                }
            }
        } else if (cmd_line.compare(0, 9, "READ_MEM ") == 0) {
            long long pid_ll = 0;
            unsigned long long addr_ull = 0, len_ull = 0;
            if (sscanf(cmd_line.c_str() + 9, "%lld %llx %llu", &pid_ll, &addr_ull, &len_ull) == 3 &&
                len_ull > 0 && len_ull <= 64ULL * 1024 * 1024) {
                std::vector<uint8_t> buf(static_cast<size_t>(len_ull));
                std::string err;
                if (MemEngine::instance().read_mem(static_cast<pid_t>(pid_ll), addr_ull, buf.data(), buf.size(), err)) {
                    uint64_t sz = buf.size();
                    send_all(fd, &sz, sizeof(sz));
                    send_all(fd, buf.data(), buf.size());
                    continue;
                }
            }
            uint64_t zero = 0;
            send_all(fd, &zero, sizeof(zero));
        } else if (cmd_line == "CAPTURE" || cmd_line == "CAPTURE_LIVE") {
            bool trig = (cmd_line == "CAPTURE_LIVE");
            CaptureResult cr;
            std::string err;
            if (ConsoleIO::instance().capture_screen(false, 0, 0, 0, 0, cr, err, trig)) {
                uint64_t sz = cr.bytes.size();
                send_all(fd, &sz, sizeof(sz));
                send_all(fd, cr.bytes.data(), cr.bytes.size());
            } else {
                uint64_t zero = 0;
                send_all(fd, &zero, sizeof(zero));
            }
        } else {
            uint64_t zero = 0;
            send_all(fd, &zero, sizeof(zero));
        }
    }
}

} // namespace ps5mod
