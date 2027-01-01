#include "log_hub.hpp"
#include "log_tail.hpp"

#include <fcntl.h>
#include <regex.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

namespace ps5mod {

LogHub& LogHub::instance() {
    static LogHub inst;
    return inst;
}

void LogHub::start() {
    if (running_.exchange(true)) return;
    create_thread(&klog_tid_, klog_thread_fn, this, kBackgroundStackBytes);
    create_thread(&shrsv_tid_, shrsv_thread_fn, this, kBackgroundStackBytes);
}

void LogHub::stop() {
    if (!running_.exchange(false)) return;
    pthread_join(klog_tid_, nullptr);
    pthread_join(shrsv_tid_, nullptr);
}

uint64_t LogHub::push(const std::string& source, const std::string& level, const std::string& msg) {
    std::string clean = msg;
    while (!clean.empty() && (clean.back() == '\n' || clean.back() == '\r')) {
        clean.pop_back();
    }
    if (clean.empty()) return latest_id();

    MutexGuard g(&mu_);
    // Deduplicate identical consecutive lines from the same source
    if (!ring_.empty()) {
        LogEntry& last = ring_.back();
        if (last.source == source && last.message == clean) {
            last.repeat_count++;
            last.ts_ms = unix_ms();
            return last.id;
        }
    }

    LogEntry e;
    e.id = next_id_++;
    e.ts_ms = unix_ms();
    e.source = source;
    e.level = level;
    e.message = std::move(clean);
    e.repeat_count = 1;

    if (ring_.size() >= kMaxEntries) {
        ring_.pop_front();
    }
    ring_.push_back(std::move(e));
    uint64_t new_id = ring_.back().id;
    std::string pushed_msg = ring_.back().message;
    // Release mutex before invoking real-time klog callback (avoids deadlock if callback queries LogHub)
    pthread_mutex_unlock(&mu_);
    if (source == "klog") {
        KlogCallback every = klog_line_cb_.load();
        if (every) every(pushed_msg);
        KlogCallback cb = klog_cb_.load();
        if (cb && is_fatal_klog_signature(pushed_msg)) {
            cb(pushed_msg);
        }
    }
    pthread_mutex_lock(&mu_);
    return new_id;
}

void LogHub::set_klog_callback(KlogCallback cb) {
    klog_cb_.store(cb);
}

bool LogHub::is_fatal_klog_signature(const std::string& line) {
    std::string low = line;
    for (char& c : low) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));

    // Runtime signal-disposition tables ("SIGSEGV:       normal") are not faults
    for (const char* tag : {"sigsegv:", "sigbus:", "sigill:"}) {
        size_t p = low.find(tag);
        if (p == std::string::npos) continue;
        p = low.find_first_not_of(" \t", p + strlen(tag));
        if (p != std::string::npos && (low.compare(p, 6, "normal") == 0 || low.compare(p, 8, "altstack") == 0)) {
            return false;
        }
    }
    // First lines of the kernel's crash dump for a game thread: "# signal: 4 (SIGILL)" (matched below by name) and
    // "# exception: 0xa0020328 (SYSTEM_XO_VIOLATION)", which has no signal name in it.
    if (low.compare(0, 12, "# exception:") == 0) return true;
    if (low.find("fatal trap") != std::string::npos) return true;
    if (low.find("kernel panic") != std::string::npos || low.find("panic:") != std::string::npos) return true;
    if (low.find("double fault") != std::string::npos || low.find("general protection fault") != std::string::npos) return true;
    if (low.find("sigsegv") != std::string::npos || low.find("sigbus") != std::string::npos ||
        low.find("sigill") != std::string::npos) return true;
    if (low.find("sceshellcore") != std::string::npos &&
        (low.find("fault") != std::string::npos || low.find("crash") != std::string::npos ||
         low.find("abort") != std::string::npos || low.find("segv") != std::string::npos ||
         low.find("died") != std::string::npos || low.find("terminated") != std::string::npos)) {
        return true;
    }
    return false;
}

uint64_t LogHub::latest_id() const {
    MutexGuard g(&mu_);
    return ring_.empty() ? 0 : ring_.back().id;
}

std::vector<LogEntry> LogHub::query(uint64_t since_id, const std::string& source,
                                    const std::string& regex_filter, size_t tail_limit) const {
    regex_t rx;
    bool use_rx = false;
    if (pattern_ok(regex_filter)) {
        if (regcomp(&rx, regex_filter.c_str(), REG_EXTENDED | REG_ICASE | REG_NOSUB) == 0) {
            use_rx = true;
        }
    }

    std::vector<LogEntry> res;
    {
        MutexGuard g(&mu_);
        for (const auto& e : ring_) {
            if (e.id <= since_id) continue;
            if (!source.empty() && source != "all" && e.source != source) continue;
            if (use_rx && regexec(&rx, e.message.c_str(), 0, nullptr, 0) != 0) continue;
            res.push_back(e);
        }
    }

    if (use_rx) regfree(&rx);

    if (tail_limit > 0 && res.size() > tail_limit) {
        res.erase(res.begin(), res.begin() + static_cast<ptrdiff_t>(res.size() - tail_limit));
    }
    return res;
}

std::string LogHub::query_json(uint64_t since_id, const std::string& source,
                               const std::string& regex_filter, size_t tail_limit) const {
    auto items = query(since_id, source, regex_filter, tail_limit);
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& e = items[i];
        if (i > 0) out += ",";
        out += "{\"id\":" + std::to_string(e.id) +
               ",\"ts_ms\":" + std::to_string(e.ts_ms) +
               ",\"source\":" + json_str(e.source) +
               ",\"level\":" + json_str(e.level) +
               ",\"msg\":" + json_str(e.message) +
               ",\"repeat\":" + std::to_string(e.repeat_count) + "}";
    }
    out += "]";
    return out;
}

void* LogHub::klog_thread_fn(void* arg) {
    static_cast<LogHub*>(arg)->klog_loop();
    return nullptr;
}

void* LogHub::shrsv_thread_fn(void* arg) {
    static_cast<LogHub*>(arg)->shrsv_loop();
    return nullptr;
}

void LogHub::klog_loop() {
    // Connect directly to klogsrv (127.0.0.1:3232) without a prior probe socket
    // so single-client klogsrv never resets our connection.
    std::string line_buf;
    char buf[1024];

    while (running_.load()) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s >= 0) {
            struct timeval tv{1, 0};
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            struct sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(3232);
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (connect(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
                klog_active_.store(true);
                while (running_.load()) {
                    ssize_t n = recv(s, buf, sizeof(buf), 0);
                    if (n > 0) {
                        line_buf.append(buf, static_cast<size_t>(n));
                        size_t nl;
                        while ((nl = line_buf.find('\n')) != std::string::npos) {
                            push("klog", "INFO", line_buf.substr(0, nl));
                            line_buf.erase(0, nl + 1);
                        }
                    } else if (n == 0) {
                        break;
                    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        break;
                    }
                }
                close(s);
                klog_active_.store(false);
                usleep(500000);
                continue;
            }
            close(s);
        }

        int fd = open("/dev/klog", O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            static bool logged_err = false;
            if (!logged_err) {
                logged_err = true;
                push("daemon", "WARN", std::string("open(/dev/klog) failed: ") + strerror(errno));
            }
            klog_active_.store(false);
            usleep(1000000);
            continue;
        }
        klog_active_.store(true);
        while (running_.load()) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n > 0) {
                line_buf.append(buf, static_cast<size_t>(n));
                size_t nl;
                while ((nl = line_buf.find('\n')) != std::string::npos) {
                    push("klog", "INFO", line_buf.substr(0, nl));
                    line_buf.erase(0, nl + 1);
                }
            } else {
                usleep(50000);
            }
        }
        close(fd);
        klog_active_.store(false);
    }
}

void LogHub::shrsv_loop() {
    // Listen on 127.0.0.1:9502 UDP for local SPRX / shrsv log messages (non-conflicting)
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct timeval tv{0, 500000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9502);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(s);
        return;
    }

    shrsv_active_.store(true);
    char buf[2048];
    while (running_.load()) {
        ssize_t n = recv(s, buf, sizeof(buf) - 1, 0);
        if (n > 0) {
            buf[n] = '\0';
            std::string msg(buf, static_cast<size_t>(n));
            std::string src = "sprx";
            if (msg.compare(0, 6, "shrsv:") == 0) {
                src = "shrsv";
                msg.erase(0, 6);
            }
            push(src, "INFO", msg);
        }
    }
    close(s);
    shrsv_active_.store(false);
}

} // namespace ps5mod
