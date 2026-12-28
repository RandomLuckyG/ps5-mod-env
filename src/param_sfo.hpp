#pragma once

// Minimal reader for PS4 param.sfo (version strings of CUSA titles). Dependency-free: unit-tested on a PC.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>

namespace ps5mod {

// Returns the value of a UTF-8 entry, or "" when the file is malformed or the key is absent.
inline std::string sfo_string(const std::string& sfo, const char* key) {
    const uint8_t* d = reinterpret_cast<const uint8_t*>(sfo.data());
    const size_t len = sfo.size();
    auto u16 = [&](size_t o) { uint16_t v; memcpy(&v, d + o, 2); return v; };
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, d + o, 4); return v; };
    if (len < 20 || memcmp(d, "\0PSF", 4) != 0) return "";
    const uint32_t keys = u32(8), data = u32(12), count = u32(16);
    if (keys > len || data > len || count > (len - 20) / 16) return "";
    const size_t key_len = strlen(key) + 1;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t e = 20 + static_cast<size_t>(i) * 16;
        const size_t k = static_cast<size_t>(keys) + u16(e);
        if (k + key_len > len || memcmp(d + k, key, key_len) != 0) continue;
        const uint32_t n = u32(e + 4);
        const uint64_t at = static_cast<uint64_t>(data) + u32(e + 12);
        if (at > len || n > len - at) return "";
        std::string out(sfo.data() + at, n);
        out.resize(strnlen(out.c_str(), out.size()));
        return out;
    }
    return "";
}

}  // namespace ps5mod
