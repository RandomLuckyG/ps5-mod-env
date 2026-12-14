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
};

} // namespace ps5mod
