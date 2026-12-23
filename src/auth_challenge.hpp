#pragma once

// Optional challenge-response login. The client asks GET /auth/challenge for a one-time nonce and proves it knows the
// PIN with  HMAC-SHA256(PIN, nonce "\n" METHOD "\n" path)  sent as  X-Auth-Response: <nonce>:<hex mac>.
// The PIN itself never travels, and a captured response cannot be replayed (nonce is single use, 30 s lifetime, and
// bound to the method and path of the request). The old X-API-Key header keeps working.
//
// Honest limit: the PIN has only 10^6 values, so someone who records one challenge and its response can still find the
// PIN offline. This login stops replay and keeps the PIN off the wire; it does NOT make a 6-digit PIN secret against a
// passive observer on the same network. Pure logic (no PS5/POSIX dependency), unit-tested on a PC
// (tests/cpp/test_auth_challenge.cpp). Not thread-safe: the caller holds a mutex.

#include <stdint.h>
#include <string.h>

#include <map>
#include <string>

namespace ps5mod {

class Sha256 {
public:
    Sha256() { reset(); }
    void reset() {
        static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        memcpy(h_, iv, sizeof(h_));
        len_ = 0;
        fill_ = 0;
    }
    void update(const void* data, size_t n) {
        const unsigned char* p = static_cast<const unsigned char*>(data);
        len_ += n;
        while (n > 0) {
            size_t take = 64 - fill_ < n ? 64 - fill_ : n;
            memcpy(buf_ + fill_, p, take);
            fill_ += take;
            p += take;
            n -= take;
            if (fill_ == 64) {
                block(buf_);
                fill_ = 0;
            }
        }
    }
    void final(unsigned char out[32]) {
        uint64_t bits = len_ * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (fill_ != 56) update(&zero, 1);
        unsigned char lenb[8];
        for (int i = 0; i < 8; ++i) lenb[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        update(lenb, 8);
        for (int i = 0; i < 8; ++i) {
            out[i * 4] = static_cast<unsigned char>(h_[i] >> 24);
            out[i * 4 + 1] = static_cast<unsigned char>(h_[i] >> 16);
            out[i * 4 + 2] = static_cast<unsigned char>(h_[i] >> 8);
            out[i * 4 + 3] = static_cast<unsigned char>(h_[i]);
        }
    }

private:
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const unsigned char* b) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (static_cast<uint32_t>(b[i * 4]) << 24) | (static_cast<uint32_t>(b[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(b[i * 4 + 2]) << 8) | static_cast<uint32_t>(b[i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], bb = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
            h = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
        }
        h_[0] += a; h_[1] += bb; h_[2] += c; h_[3] += d; h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
    }

    uint32_t h_[8];
    unsigned char buf_[64];
    size_t fill_;
    uint64_t len_;
};

inline std::string to_hex_lower(const unsigned char* d, size_t n) {
    static const char* hx = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        s.push_back(hx[d[i] >> 4]);
        s.push_back(hx[d[i] & 15]);
    }
    return s;
}

inline void hmac_sha256(const std::string& key, const std::string& msg, unsigned char out[32]) {
    unsigned char k[64] = {0};
    if (key.size() > 64) {
        Sha256 s;
        s.update(key.data(), key.size());
        s.final(k);
    } else {
        memcpy(k, key.data(), key.size());
    }
    unsigned char ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    unsigned char inner[32];
    Sha256 a;
    a.update(ipad, 64);
    a.update(msg.data(), msg.size());
    a.final(inner);
    Sha256 b;
    b.update(opad, 64);
    b.update(inner, 32);
    b.final(out);
}

// What the client signs and the server recomputes.
inline std::string challenge_mac(const std::string& pin, const std::string& nonce, const std::string& method,
                                 const std::string& path) {
    unsigned char out[32];
    hmac_sha256(pin, nonce + "\n" + method + "\n" + path, out);
    return to_hex_lower(out, 32);
}

inline bool const_time_equal(const std::string& a, const std::string& b) {
    unsigned char diff = a.size() == b.size() ? 0 : 1;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

// Outstanding nonces: single use, short lifetime, bounded count (an unauthenticated client cannot grow it).
class ChallengeStore {
public:
    static constexpr int64_t kTtlSeconds = 30;
    static constexpr size_t kMaxOutstanding = 64;

    // `nonce` must come from a random source (hex string). Returns false when the table is full of live nonces.
    bool add(const std::string& nonce, int64_t now) {
        expire(now);
        if (live_.size() >= kMaxOutstanding) return false;
        live_[nonce] = now + kTtlSeconds;
        return true;
    }
    // Consumes the nonce whether or not the MAC is right (one try per challenge).
    bool consume(const std::string& nonce, int64_t now) {
        expire(now);
        auto it = live_.find(nonce);
        if (it == live_.end()) return false;
        live_.erase(it);
        return true;
    }
    size_t size() const { return live_.size(); }

private:
    void expire(int64_t now) {
        for (auto it = live_.begin(); it != live_.end();) {
            if (now >= it->second) it = live_.erase(it); else ++it;
        }
    }
    std::map<std::string, int64_t> live_;
};

// Optional strong secret (config.json "auth_secret"): 32..128 hex characters. When set it replaces the PIN as the
// HMAC key, so a recorded challenge/response can no longer be brute-forced offline (6-digit PIN: 10^6 guesses).
inline bool is_auth_secret(const std::string& s) {
    if (s.size() < 32 || s.size() > 128) return false;
    for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}
inline const std::string& pick_challenge_key(const std::string& secret, const std::string& pin) {
    return is_auth_secret(secret) ? secret : pin;
}

// "<nonce>:<hex mac>" -> parts. Nonce and mac must be lowercase hex of sane length.
inline bool parse_auth_response(const std::string& v, std::string& nonce, std::string& mac) {
    size_t c = v.find(':');
    if (c == std::string::npos) return false;
    nonce = v.substr(0, c);
    mac = v.substr(c + 1);
    auto hex = [](const std::string& s, size_t lo, size_t hi) {
        if (s.size() < lo || s.size() > hi) return false;
        for (char ch : s) if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
        return true;
    };
    return hex(nonce, 16, 64) && hex(mac, 64, 64);
}

} // namespace ps5mod
