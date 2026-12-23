#pragma once
// Token for the loopback PKG URL: random bytes, hex encoded.
#include <cstddef>
#include <string>

namespace ps5mod {

inline std::string hex_token(const unsigned char* bytes, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s.push_back(d[bytes[i] >> 4]);
        s.push_back(d[bytes[i] & 15]);
    }
    return s;
}

}  // namespace ps5mod
