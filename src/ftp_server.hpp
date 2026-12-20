#pragma once

#include "common.hpp"

namespace ps5mod {

class FtpServer {
public:
    static FtpServer& instance();

    bool start(uint16_t preferred_port = 1337);
    void stop();

    bool running() const { return running_.load(); }
    uint16_t active_port() const { return port_; }

    // Live transfer progress (for GET /ftp/progress): active transfers plus the last finished one.
    std::string progress_json();
    int  xfer_begin(const std::string& path, bool upload, uint64_t total);
    void xfer_update(int slot, uint64_t bytes);
    void xfer_end(int slot, bool ok);

private:
    FtpServer() = default;
    static void* accept_thread_fn(void* arg);
    static void* client_thread_fn(void* arg);
    void accept_loop();
    void handle_client(int ctrl_fd);

    int bind_port(uint16_t preferred, uint16_t& bound_out);
    bool acquire_slot();
    void release_slot();

    static constexpr int kMaxClients = 8;
    std::atomic<bool> running_{false};
    std::atomic<int> active_clients_{0};
    pthread_mutex_t slot_mu_ = PTHREAD_MUTEX_INITIALIZER;
    int listen_fd_ = -1;
    uint16_t port_ = 1337;
    pthread_t accept_tid_{};

    struct Xfer {
        bool active = false, upload = false, ok = false;
        std::string path;
        uint64_t total = 0, bytes = 0;
        uint64_t start_ms = 0, end_ms = 0;
    };
    static constexpr int kXferSlots = 8;
    Xfer xfer_[kXferSlots];
    Xfer last_done_;
    pthread_mutex_t xfer_mu_ = PTHREAD_MUTEX_INITIALIZER;
};

} // namespace ps5mod
