#include "net_server.hpp"
#include "route_hint.hpp"
#include "http_limits.hpp"
#include "local_token.hpp"
#include "safety.hpp"
#include "log_hub.hpp"
#include "mem_engine.hpp"
#include "injector.hpp"
#include "vfs_save.hpp"
#include "console_io.hpp"
#include "selftest.hpp"
#include "ftp_server.hpp"
#include "webui.hpp"
#include "handlers/handlers.hpp"
#include <signal.h>
#include <strings.h>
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

    create_thread(&http_tid_, http_accept_fn, this, kBackgroundStackBytes);
    create_thread(&bin_tid_, bin_accept_fn, this, kBackgroundStackBytes);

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
        pthread_attr_setstacksize(&attr, kClientStackBytes);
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
        pthread_attr_setstacksize(&attr, kClientStackBytes);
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
    unsigned char rnd[16];
    bool rnd_ok = false;
    if (int rfd = open("/dev/urandom", O_RDONLY); rfd >= 0) {
        rnd_ok = read(rfd, rnd, sizeof(rnd)) == static_cast<ssize_t>(sizeof(rnd));
        close(rfd);
    }
    if (!rnd_ok) { pthread_mutex_unlock(&g_lpkg_mu); return ""; }   // no random source: no URL (the caller reports it)
    std::string tok = hex_token(rnd, sizeof(rnd));
    ++g_lpkg_seq;
    g_lpkg_map[tok] = path;
    pthread_mutex_unlock(&g_lpkg_mu);
    return "http://127.0.0.1:" + std::to_string(http_port_) + "/localpkg/" + tok + "/package.pkg";
}

static void serve_local_pkg(int fd, const HttpRequest& req) {
    // Loopback only; the token is 128 random bits and was minted by an authenticated /pkg/install call.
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
    std::string auth_resp_header;
    std::string pre_method, pre_path;
    bool preauth_ok = false;
    bool preauth_rejected = false;
    const std::string peer = peer_address(fd);

    const uint64_t t0 = monotonic_ms();
    while (raw.size() < kMaxBody + 64 * 1024) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (hdr_end == std::string::npos) {
            hdr_end = raw.find("\r\n\r\n");
            // Before login a client may not make the daemon buffer more than 16 KB of headers or hold the connection
            // with a slow drip.
            const httplimits::HeaderState hs = httplimits::header_state(hdr_end, raw.size(), monotonic_ms() - t0);
            if (hs == httplimits::HeaderState::TooLarge || hs == httplimits::HeaderState::TooSlow) {
                const char* st = hs == httplimits::HeaderState::TooLarge ? "431 Request Header Fields Too Large" : "408 Request Timeout";
                std::string r = std::string("HTTP/1.1 ") + st + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                send(fd, r.data(), r.size(), 0);
                return;
            }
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
                        if (line.size() > 16 && strncasecmp(line.c_str(), "x-auth-response:", 16) == 0) {
                            auth_resp_header = line.substr(16);
                            while (!auth_resp_header.empty() && isspace(static_cast<unsigned char>(auth_resp_header.front())))
                                auth_resp_header.erase(0, 1);
                        }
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
                if (content_length > kMaxPreAuthBody) {
                    // Large body: log in first, either with the PIN or with a challenge response signed over method + path.
                    std::string line1 = raw.substr(0, raw.find("\r\n"));
                    size_t a = line1.find(' '), b = a == std::string::npos ? a : line1.find(' ', a + 1);
                    if (b != std::string::npos) {
                        pre_method = line1.substr(0, a);
                        pre_path = line1.substr(a + 1, b - a - 1);
                        size_t q = pre_path.find('?');
                        if (q != std::string::npos) pre_path.resize(q);
                    }
                    if (!auth_resp_header.empty() && key_header.empty()) {
                        preauth_ok = SafetyGuard::instance().check_challenge_response(auth_resp_header, pre_method, pre_path, peer);
                    } else {
                        preauth_ok = SafetyGuard::instance().check_api_key(key_header, peer);
                    }
                    if (!preauth_ok) {
                        preauth_rejected = true;
                        break;
                    }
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
    req.client_fd = fd;
    req.preauthenticated = preauth_ok;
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
            "Bodies over 64 KB need a valid login (X-API-Key, or X-Auth-Response from GET /auth/challenge) before they are read.");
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
    else if (resp.status == 409) status_text = "Conflict";
    else if (resp.status == 416) status_text = "Range Not Satisfiable";
    else if (resp.status == 413) status_text = "Payload Too Large";
    else if (resp.status == 500) status_text = "Internal Server Error";
    else if (resp.status == 503) status_text = "Service Unavailable";

    std::string out_hdr = "HTTP/1.1 " + std::to_string(resp.status) + " " + status_text + "\r\n"
                          "Content-Type: " + resp.content_type + "\r\n"
                          "Content-Length: " + std::to_string(resp.body.size()) + "\r\n"
                          + resp.extra_headers +
                          "Cache-Control: no-store, no-cache, must-revalidate\r\n"
                          "Connection: close\r\n\r\n";
    send_all(fd, out_hdr.data(), out_hdr.size());
    if (!resp.body.empty()) {
        send_all(fd, resp.body.data(), resp.body.size());
    }
}

static bool is_local_host_header(const std::string& host) {
    std::string h = host.substr(0, host.find(':'));
    for (char& c : h) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (h.empty() || h == "localhost" || h == "ps5") return true;
    if (h.size() > 6 && h.compare(h.size() - 6, 6, ".local") == 0) return true;
    struct in_addr ip{};
    return inet_pton(AF_INET, h.c_str(), &ip) == 1;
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
        resp.body = ok_resp("{\"status\":\"up\",\"version\":" + json_str(PS5_MOD_ENV_VERSION) + ",\"flavor\":" + json_str(PS5_MOD_ENV_FLAVOR) +
                            ",\"http_port\":" + std::to_string(http_port_) +
                            ",\"bin_port\":" + std::to_string(bin_port_) +
                            ",\"ftp_port\":" + std::to_string(FtpServer::instance().active_port()) + "}");
        return resp;
    }

    // Optional challenge-response login: ask for a one-time nonce, answer with X-Auth-Response (auth_challenge.hpp).
    if (req.method == "GET" && req.path == "/auth/challenge") {
        std::string nonce = SafetyGuard::instance().issue_challenge();
        if (nonce.empty()) {
            resp.status = 503;
            resp.body = err_resp("E_CHALLENGE_UNAVAILABLE", "Too many open challenges or no random source; retry in a few seconds");
            return resp;
        }
        resp.body = ok_resp("{\"nonce\":" + json_str(nonce) + ",\"ttl_s\":30,\"algorithm\":\"HMAC-SHA256\"," +
                            "\"signs\":\"nonce + LF + METHOD + LF + path\",\"header\":\"X-Auth-Response: <nonce>:<hex mac>\"}");
        return resp;
    }

    // Everything below requires the API key (or a challenge response). ?key= is accepted only for screenshots (<img> tags).
    std::string key = header_value(req, "x-api-key");
    const std::string auth_resp = header_value(req, "x-auth-response");
    if (key.empty() && req.method == "GET" && req.path.compare(0, 8, "/capture") == 0 && req.params.count("key")) {
        key = req.params.at("key");
    }
    const bool authed = req.preauthenticated ? true : !auth_resp.empty() && key.empty()
                            ? SafetyGuard::instance().check_challenge_response(auth_resp, req.method, req.path, req.peer)
                            : SafetyGuard::instance().check_api_key(key, req.peer);
    if (!authed) {
        resp.status = 401;
        resp.body = err_resp("E_UNAUTHORIZED",
            "Send the 6-digit PIN in X-API-Key (startup notification, or config.json), or log in with GET /auth/challenge + X-Auth-Response. 5 wrong tries lock access for 60 s.");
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

    if (handle_ai(req, jbody, resp)) return resp;
    if (handle_fs(req, jbody, resp)) return resp;
    if (handle_logs(req, jbody, resp)) return resp;
    if (handle_proc(req, jbody, resp)) return resp;
    if (handle_mem(req, jbody, resp)) return resp;
    if (handle_scan(req, jbody, resp)) return resp;
    if (handle_hooks(req, jbody, resp)) return resp;
    if (handle_debug(req, jbody, resp)) return resp;
    if (handle_watch(req, jbody, resp)) return resp;
    if (handle_exec(req, jbody, resp)) return resp;
    if (handle_sprx(req, jbody, resp)) return resp;
    if (handle_patch(req, jbody, resp)) return resp;
    if (handle_vfs_save(req, jbody, resp)) return resp;
    if (handle_observe(req, jbody, resp)) return resp;
    if (handle_macro(req, jbody, resp)) return resp;
    if (handle_console(req, jbody, resp)) return resp;
    if (handle_mods(req, jbody, resp)) return resp;
    if (handle_selftest(req, jbody, resp)) return resp;

    resp.status = 404;
    static const char* const kRoutes[] = {
#include "route_list.inc"
    };
    std::string hint = "Unknown endpoint: " + req.method + " " + req.path + " (daemon " PS5_MOD_ENV_VERSION;
    const auto near_ones = routehint::nearest(req.path, kRoutes, sizeof(kRoutes) / sizeof(kRoutes[0]));
    for (size_t i = 0; i < near_ones.size(); ++i) hint += (i ? ", " : "; did you mean ") + near_ones[i];
    hint += ")";
    resp.body = err_resp("E_NOT_FOUND", hint, "{\"version\":" + json_str(PS5_MOD_ENV_VERSION) + "}");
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
            if (cmd_line == "CHALLENGE") {   // challenge login for the binary stream: sign nonce + LF + "BIN" + LF + "/"
                std::string nonce = SafetyGuard::instance().issue_challenge();
                if (nonce.empty()) break;
                nonce += "\n";
                send_all(fd, nonce.data(), nonce.size());
                continue;
            }
            const bool by_response = cmd_line.compare(0, 6, "AUTHR ") == 0;
            if (by_response) {
                if (!SafetyGuard::instance().check_challenge_response(cmd_line.substr(6), "BIN", "/", peer_address(fd))) break;
            } else if (cmd_line.compare(0, 5, "AUTH ") != 0 || !SafetyGuard::instance().check_api_key(cmd_line.substr(5), peer_address(fd))) {
                break;
            }
            authed = true;
            const char* ok_msg = "OK\n";
            send_all(fd, ok_msg, strlen(ok_msg));
            continue;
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
