#pragma once
// Whether a process state (as returned by MemEngine::process_state) means "still running".
// kill(pid, 0) succeeds for a zombie too, so the state decides, not the signal call.
#include <string>

namespace ps5mod {

inline bool proc_state_is_alive(const std::string& state) {
    return !state.empty() && state != "ZOMB";
}

}  // namespace ps5mod
