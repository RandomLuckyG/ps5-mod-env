#pragma once
// Bookkeeping for removing a hook. A hook is claimed (marked inactive) so two removals cannot race; when restoring the
// original bytes fails the claim is given back so the removal can be tried again.
#include <cstdint>
#include <vector>

namespace ps5mod {
namespace hookstate {

// Finds the active entry with this id, marks it inactive and copies it to `out`. False when there is none.
template <typename Entry>
bool claim_for_removal(std::vector<Entry>& entries, uint64_t id, Entry& out) {
    for (auto& e : entries) {
        if (e.id == id && e.active) {
            out = e;
            e.active = false;
            return true;
        }
    }
    return false;
}

// Gives the claim back after a failed restore. False when the entry does not exist or is already active.
template <typename Entry>
bool release_claim(std::vector<Entry>& entries, uint64_t id) {
    for (auto& e : entries) {
        if (e.id == id && !e.active) {
            e.active = true;
            return true;
        }
    }
    return false;
}

}  // namespace hookstate
}  // namespace ps5mod
