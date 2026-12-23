#pragma once
// Applies the hook requests of plugins (docs/SDK_DESIGN.md "daemon-mediated hooks"). OFF unless config.json has
// "plugin_hooks": true. The pure parsing and limits live in plugin_hooks.hpp (unit tested).
#include "common.hpp"
#include "plugin_hooks.hpp"

namespace ps5mod {

class PluginHooks {
public:
    static PluginHooks& instance();
    // Called by the console watchdog (every 500 ms). Does nothing while plugin hooks are off.
    void poll();
    // The game is gone: remove every hook that plugins asked for.
    void on_game_exited();
    // Removes all plugin hooks now (operator action). Returns how many were removed.
    size_t clear();
    std::string status_json();

private:
    PluginHooks() = default;
    void handle_file(const std::string& name);
    void answer(int32_t pid, uint32_t seq, const std::string& text);
    size_t clear_locked();
    pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    plughook::Owners owners_;
    bool dir_ready_ = false;
    uint64_t handled_ = 0;
    uint64_t refused_ = 0;
    std::string last_error_;
};

}  // namespace ps5mod
