#pragma once

#include "common.hpp"
#include <deque>

namespace ps5mod {

struct LogEntry {
    uint64_t id = 0;
    uint64_t ts_ms = 0;
    std::string source; // "klog", "shrsv", "daemon", "sprx", "safety", "watchdog"
    std::string level;  // "DEBUG", "INFO", "WARN", "ERROR"
    std::string message;
    uint32_t repeat_count = 1;
};

class LogHub {
public:
    static LogHub& instance();

    void start();
    void stop();

    uint64_t push(const std::string& source, const std::string& level, const std::string& msg);
    uint64_t latest_id() const;

    std::vector<LogEntry> query(uint64_t since_id, const std::string& source,
                                const std::string& regex_filter, size_t tail_limit) const;

    std::string query_json(uint64_t since_id, const std::string& source,
                           const std::string& regex_filter, size_t tail_limit) const;

    bool klog_active() const { return klog_active_.load(); }
    bool shrsv_active() const { return shrsv_active_.load(); }

    // Real-time klog line hook for Panic & Fault Watchdog
    using KlogCallback = void (*)(const std::string& line);
    void set_klog_callback(KlogCallback cb);
    void set_klog_line_callback(KlogCallback cb) { klog_line_cb_.store(cb); }   // every klog line; must be quick
    static bool is_fatal_klog_signature(const std::string& line);

private:
    LogHub() = default;
    static void* klog_thread_fn(void* arg);
    static void* shrsv_thread_fn(void* arg);
    void klog_loop();
    void shrsv_loop();

    static constexpr size_t kMaxEntries = 2048;

    mutable pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    std::deque<LogEntry> ring_;
    uint64_t next_id_ = 1;
    std::atomic<bool> running_{false};
    std::atomic<bool> klog_active_{false};
    std::atomic<bool> shrsv_active_{false};
    std::atomic<KlogCallback> klog_cb_{nullptr};
    std::atomic<KlogCallback> klog_line_cb_{nullptr};
    pthread_t klog_tid_{};
    pthread_t shrsv_tid_{};
};

} // namespace ps5mod
