#pragma once
// Limits for the part of an HTTP request that is read before anybody has logged in. Pure logic, no sockets.
#include <cstddef>
#include <cstdint>
#include <string>

namespace ps5mod {
namespace httplimits {

constexpr size_t kMaxHeaderBytes = 16 * 1024;       // request line + headers
constexpr uint64_t kHeaderDeadlineMs = 15000;       // the whole header block must arrive within this time

enum class HeaderState { NeedMore, Ready, TooLarge, TooSlow };

// header_end: position of the blank line that ends the headers, or std::string::npos when it has not arrived yet.
inline HeaderState header_state(size_t header_end, size_t buffered, uint64_t elapsed_ms) {
    if (header_end != std::string::npos) return header_end > kMaxHeaderBytes ? HeaderState::TooLarge : HeaderState::Ready;
    if (buffered > kMaxHeaderBytes) return HeaderState::TooLarge;
    if (elapsed_ms > kHeaderDeadlineMs) return HeaderState::TooSlow;
    return HeaderState::NeedMore;
}

}  // namespace httplimits
}  // namespace ps5mod
