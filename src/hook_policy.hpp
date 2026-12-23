#pragma once
// Decides whether a detour may be installed from what the prologue decoder found.
#include "x86_prologue.hpp"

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

}  // namespace hookpolicy
}  // namespace ps5mod
