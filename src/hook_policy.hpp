#pragma once
// Decides whether a detour may be installed from what the prologue decoder found.
#include "x86_prologue.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ps5mod {
namespace hookpolicy {

enum class Decision { Use, RefuseUnsafe, RefuseUnknown };

// window_ok: the bytes at the target could be read for the check. allow_unknown: the caller accepts the old behaviour
// (assume the displaced bytes end on an instruction boundary) for code the decoder does not know.
inline Decision decide(bool window_ok, x86p::Kind kind, bool allow_unknown) {
    if (window_ok && kind == x86p::Kind::PositionDependent) return Decision::RefuseUnsafe;
    if (window_ok && kind == x86p::Kind::Ok) return Decision::Use;
    return allow_unknown ? Decision::Use : Decision::RefuseUnknown;
}

// A mode with a typing mistake must not become a jump to the value.
inline bool mode_ok(const std::string& mode) { return mode == "detour" || mode == "ret_int" || mode == "ret_float"; }

// An active hook of the same process whose bytes overlap: the second one would save the first one's jump as "original".
template <typename Entry>
uint64_t overlapping(const std::vector<Entry>& hooks, int pid, uint64_t addr, size_t len) {
    for (const auto& h : hooks) {
        if (h.active && h.pid == pid && addr < h.target_addr + h.orig_bytes.size() && h.target_addr < addr + len) return h.id;
    }
    return 0;
}

// DR7 bits of a hardware watchpoint. The CPU ignores the low address bits of a size, and wants length 0 for "exec".
inline bool watch_bits(const std::string& access, int size, uint64_t addr, uint64_t& rw, uint64_t& len, std::string& err) {
    if (access == "exec") { rw = 0; len = 0; return true; }
    if (access == "write") rw = 1;
    else if (access == "rw" || access == "readwrite") rw = 3;
    else { err = "access is write, rw or exec"; return false; }
    if (size == 1) len = 0;
    else if (size == 2) len = 1;
    else if (size == 4) len = 3;
    else if (size == 8) len = 2;
    else { err = "size is 1, 2, 4 or 8"; return false; }
    if (addr % static_cast<uint64_t>(size)) { err = "the address has to be a multiple of the size (" + std::to_string(size) + ")"; return false; }
    return true;
}

// Offset in the game's image, or 0 for system code. System modules are above 32 GB; a game that ASLR put up there
// itself is taken as at most 1 GB large.
inline uint64_t rva_in_image(uint64_t rip, uint64_t base) {
    const uint64_t limit = base < 0x800000000ULL ? 0x800000000ULL : base + 0x40000000ULL;
    return (base && rip >= base && rip < limit) ? rip - base : 0;
}

// What the image base says about ASLR, for the log of the firmware check.
inline std::string aslr_note(uint64_t base) {
    if (base == 0x400000) return "off: the game is at the usual 0x400000";
    return "ON: the game is not at 0x400000. ps5-mod-env reads the real address and works with offsets, but cheats, payloads and "
           "launchers with fixed addresses fail. Firmware 14.xx needs a kstuff that turns ASLR off";
}

}  // namespace hookpolicy
}  // namespace ps5mod
