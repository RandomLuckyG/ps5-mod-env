#pragma once

#include "common.hpp"

namespace ps5mod {

struct HttpRequest {
    std::string method;
    std::string path;
    std::string query;
    std::unordered_map<std::string, std::string> headers;
    std::unordered_map<std::string, std::string> params;
    std::string body;
    std::string peer;  // client IPv4 address, "" if unknown
    int client_fd = -1;  // for requests that wait: see client_gone()
    bool preauthenticated = false;  // a large body was only read after a valid login; do not consume a second nonce
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "application/json";
    std::string body;
    std::string extra_headers;  // complete lines, each ending in CRLF
};

class NetServer {
public:
    static NetServer& instance();

    bool start(uint16_t http_port, uint16_t bin_port);
    void stop();
    bool running() const { return running_.load(); }

    uint16_t active_http_port() const { return http_port_; }
    uint16_t active_bin_port() const { return bin_port_; }
    std::string register_local_pkg(const std::string& path);

private:
    NetServer() = default;
    static void* http_accept_fn(void* arg);
    static void* bin_accept_fn(void* arg);
    static void* http_client_fn(void* arg);
    static void* bin_client_fn(void* arg);

    void http_accept_loop();
    void bin_accept_loop();
    void handle_http_client(int fd);
    void handle_bin_client(int fd);
    HttpResponse dispatch(const HttpRequest& req);

    int bind_with_shift(uint16_t preferred_port, uint16_t& bound_port_out);
    bool acquire_client_slot();
    void release_client_slot();

    static constexpr int kMaxClients = 16;

    std::atomic<bool> running_{false};
    std::atomic<int> active_clients_{0};
    pthread_mutex_t slot_mu_ = PTHREAD_MUTEX_INITIALIZER;

    int http_listen_fd_ = -1;
    int bin_listen_fd_ = -1;
    uint16_t http_port_ = 9500;
    uint16_t bin_port_ = 9501;
    pthread_t http_tid_{};
    pthread_t bin_tid_{};
};

} // namespace ps5mod
