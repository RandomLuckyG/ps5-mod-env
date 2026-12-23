#pragma once
// Decides whether it is safe to overwrite code while the game's threads are stopped.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ps5mod {
namespace hookquiesce {

// A stopped thread resumes at its RIP. If that is strictly inside the bytes being replaced (after the first byte,
// before the end), it would continue in the middle of the new instruction. RIP equal to the start is fine: the thread
// has not run the old first instruction yet and will run the new one from its beginning.
inline bool rip_inside_patch(const std::vector<uint64_t>& rips, uint64_t addr, size_t len) {
    for (uint64_t r : rips)
        if (r > addr && r < addr + len) return true;
    return false;
}

}  // namespace hookquiesce
}  // namespace ps5mod
