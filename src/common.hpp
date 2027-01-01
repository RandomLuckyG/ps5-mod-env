#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <atomic>

#ifndef PS5_MOD_ENV_VERSION
#define PS5_MOD_ENV_VERSION "1.3.3"
#endif

// "tester" build (make tester): same sources, but the opt-in features (VFS redirects, plugin hooks) are ON unless
// config.json says otherwise, so a tester on another firmware exercises everything. Release builds: "release".
#ifdef PS5_MOD_ENV_TESTER
#define PS5_MOD_ENV_FLAVOR "tester"
#define PS5_MOD_ENV_OPTIN_DEFAULT true
#else
#define PS5_MOD_ENV_FLAVOR "release"
#define PS5_MOD_ENV_OPTIN_DEFAULT false
#endif

// PS5 libkernel notification request
extern "C" {
struct ps5_notify_request {
    char reserved[45];
    char message[3075];
};
int sceKernelSendNotificationRequest(int device, ps5_notify_request* req, size_t size, int blocking);
}

namespace ps5mod {

// Every daemon thread gets an explicit stack. The platform default is not documented, and a small one made the
// daemon die at the first FTP data connection (found on a console in v1.1.1 testing).
// 1 MB was tried and is NOT enough: on a console (Stormboy, firmware 13.60) the daemon lost its system access
// (process list, directories, game lookup) after the second 64 MB snapshot scan, 3 runs out of 3. 4 MB passed
// 5 scans in a row. Do not lower it without repeating that test on a console.
constexpr size_t kClientStackBytes = 4 * 1024 * 1024;  // threads that run request handlers
constexpr size_t kBackgroundStackBytes = 512 * 1024;   // accept loops, watchdogs, log readers
inline int create_thread(pthread_t* t, void* (*fn)(void*), void* arg, size_t stack_bytes) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, stack_bytes);
    int rc = pthread_create(t, &a, fn, arg);
    pthread_attr_destroy(&a);
    return rc;
}

inline uint64_t monotonic_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

inline uint64_t unix_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

inline uint64_t fnv1a_64(const uint8_t* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

inline std::string hex_u64(uint64_t v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

inline std::string hex_encode(const uint8_t* data, size_t len) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[i * 2]     = kHex[(data[i] >> 4) & 0xF];
        out[i * 2 + 1] = kHex[data[i] & 0xF];
    }
    return out;
}

inline int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline bool hex_decode(const std::string& hex, std::vector<uint8_t>& out) {
    out.clear();
    std::string clean;
    clean.reserve(hex.size());
    for (char c : hex) {
        if (!isspace(static_cast<unsigned char>(c)) && c != ':' && c != '-') {
            clean.push_back(c);
        }
    }
    if (clean.size() >= 2 && clean[0] == '0' && (clean[1] == 'x' || clean[1] == 'X')) {
        clean.erase(0, 2);
    }
    if (clean.size() % 2 != 0) return false;
    out.reserve(clean.size() / 2);
    for (size_t i = 0; i < clean.size(); i += 2) {
        int hi = hex_nibble(clean[i]);
        int lo = hex_nibble(clean[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

inline std::string base64_encode(const uint8_t* data, size_t len) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64[(v >> 18) & 0x3F]);
        out.push_back(kB64[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kB64[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kB64[v & 0x3F] : '=');
    }
    return out;
}

inline bool base64_decode(const std::string& in, std::vector<uint8_t>& out) {
    static const int8_t kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    out.clear();
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : in) {
        if (isspace(c) || c == '=') continue;
        int d = kDec[c];
        if (d < 0) return false;
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return true;
}

// Length of the UTF-8 character at s[i], 0 when the bytes are not valid UTF-8.
inline size_t utf8_len(const std::string& s, size_t i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const size_t n = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
    if (n == 0 || i + n > s.size()) return 0;
    for (size_t k = 1; k < n; ++k) {
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return 0;
    }
    if (n > 2) {
        const unsigned char d = static_cast<unsigned char>(s[i + 1]);
        if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return 0;
    }
    return n;
}

inline void utf8_append(std::string& out, uint32_t cp) {
    if (cp < 0x80) { out.push_back(static_cast<char>(cp)); return; }
    if (cp < 0x800) out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    else {
        if (cp < 0x10000) out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        }
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    }
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
}

// Text from game memory or a cut log line can hold any bytes: what is not UTF-8 becomes U+FFFD, the answer stays valid JSON.
inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x80) {
            const size_t n = utf8_len(s, i);
            if (n) { out.append(s, i, n); i += n - 1; }
            else out += "\\ufffd";
            continue;
        }
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

inline std::string json_str(const std::string& s) {
    return "\"" + json_escape(s) + "\"";
}

// NaN and infinity do not exist in JSON: they are written as null.
inline std::string json_float(double v, int digits = 7) {
    if (!isfinite(v)) return "null";
    char buf[48];
    snprintf(buf, sizeof(buf), "%.*g", digits, v);
    return buf;
}

// "755" / "0644" -> permission bits; setuid, setgid and sticky are refused.
template <typename Mode>
inline bool parse_octal_mode(const std::string& s, Mode& out) {
    if (s.size() < 3 || s.size() > 4) return false;
    unsigned v = 0;
    for (char c : s) {
        if (c < '0' || c > '7') return false;
        v = v * 8 + static_cast<unsigned>(c - '0');
    }
    if (v > 0777) return false;
    out = static_cast<Mode>(v);
    return true;
}

inline std::string make_response(bool ok, const std::string& code,
                                 const std::string& data_json = "{}",
                                 const std::string& hint = "") {
    std::string out;
    out.reserve(data_json.size() + code.size() + hint.size() + 64);
    out += "{\"ok\":";
    out += ok ? "true" : "false";
    out += ",\"code\":";
    out += json_str(code);
    out += ",\"data\":";
    out += data_json.empty() ? "{}" : data_json;
    out += ",\"hint\":";
    out += json_str(hint);
    out += "}";
    return out;
}

inline std::string ok_resp(const std::string& data_json = "{}", const std::string& hint = "") {
    return make_response(true, "E_OK", data_json, hint);
}

inline std::string err_resp(const std::string& code, const std::string& hint = "",
                            const std::string& data_json = "{}") {
    return make_response(false, code, data_json, hint);
}

// Lightweight exception-free JSON value for parsing request bodies & configs
struct JsonVal {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool bval = false;
    double nval = 0.0;
    int64_t ival = 0;
    std::string sval;
    std::vector<JsonVal> aval;
    std::unordered_map<std::string, JsonVal> oval;

    bool has(const std::string& k) const {
        return type == Object && oval.find(k) != oval.end();
    }
    const JsonVal* get(const std::string& k) const {
        if (type != Object) return nullptr;
        auto it = oval.find(k);
        return (it == oval.end()) ? nullptr : &it->second;
    }
    std::string str(const std::string& k, const std::string& def = "") const {
        const JsonVal* v = get(k);
        return (v && v->type == String) ? v->sval : def;
    }
    // A value that may be sent as text or as a JSON number ("value": 100 and "value": "100" mean the same).
    std::string text(const std::string& k, const std::string& def = "") const {
        const JsonVal* v = get(k);
        if (!v || v->type != Number) return str(k, def);
        if (v->nval == static_cast<double>(v->ival)) return std::to_string(v->ival);
        char buf[40];
        snprintf(buf, sizeof(buf), "%.17g", v->nval);
        return buf;
    }
    // The value itself as a number or as text ("0x1F00"), for lists. False when it is neither.
    bool as_u64(uint64_t& out) const {
        if (type == Number) { out = static_cast<uint64_t>(ival); return true; }
        if (type == Bool) { out = bval ? 1 : 0; return true; }
        if (type != String || sval.empty()) return false;
        char* end = nullptr;
        out = sval[0] == '-' ? static_cast<uint64_t>(strtoll(sval.c_str(), &end, 0)) : strtoull(sval.c_str(), &end, 0);
        return end != sval.c_str() && *end == '\0';
    }
    int64_t i64(const std::string& k, int64_t def = 0) const {
        const JsonVal* v = get(k);
        if (!v) return def;
        if (v->type == Number) return v->ival;
        if (v->type == String && !v->sval.empty()) {
            char* end = nullptr;
            int64_t parsed = strtoll(v->sval.c_str(), &end, 0);
            if (end && end != v->sval.c_str()) return parsed;
        }
        return def;
    }
    uint64_t u64(const std::string& k, uint64_t def = 0) const {
        const JsonVal* v = get(k);
        if (!v) return def;
        if (v->type == Number) return static_cast<uint64_t>(v->ival);
        if (v->type == String && !v->sval.empty()) {
            char* end = nullptr;
            uint64_t parsed = strtoull(v->sval.c_str(), &end, 0);
            if (end && end != v->sval.c_str()) return parsed;
        }
        return def;
    }
    double f64(const std::string& k, double def = 0.0) const {
        const JsonVal* v = get(k);
        if (!v) return def;
        if (v->type == Number) return v->nval;
        if (v->type == String && !v->sval.empty()) return strtod(v->sval.c_str(), nullptr);
        return def;
    }
    bool boolean(const std::string& k, bool def = false) const {
        const JsonVal* v = get(k);
        if (!v) return def;
        if (v->type == Bool) return v->bval;
        if (v->type == Number) return v->ival != 0;
        if (v->type == String) return v->sval == "true" || v->sval == "1";
        return def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s), pos_(0) {}

    bool parse(JsonVal& out) {
        skip_ws();
        if (!parse_val(out, 0)) return false;
        skip_ws();
        return pos_ == s_.size();
    }

    // Byte offset where parsing stopped (meaningful after parse() returned false).
    size_t error_pos() const { return pos_; }

private:
    const std::string& s_;
    size_t pos_;

    void skip_ws() {
        while (pos_ < s_.size() && isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    bool parse_val(JsonVal& out, int depth) {
        if (depth > 32) return false;
        skip_ws();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return parse_obj(out, depth + 1);
        if (c == '[') return parse_arr(out, depth + 1);
        if (c == '"') {
            out.type = JsonVal::String;
            return parse_str(out.sval);
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4; out.type = JsonVal::Bool; out.bval = true; return true;
        }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5; out.type = JsonVal::Bool; out.bval = false; return true;
        }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4; out.type = JsonVal::Null; return true;
        }
        if (c == '-' || isdigit(static_cast<unsigned char>(c))) {
            return parse_num(out);
        }
        return false;
    }

    bool parse_str(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        // Characters above U+FFFF come as two halves
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            const size_t back = pos_;
                            uint32_t low = 0;
                            pos_ += 2;
                            if (!parse_hex4(low)) return false;
                            if (low >= 0xDC00 && low <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                            else pos_ = back;
                        }
                        utf8_append(out, cp >= 0xD800 && cp <= 0xDFFF ? 0xFFFD : cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_hex4(uint32_t& cp) {
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            int n = hex_nibble(s_[pos_++]);
            if (n < 0) return false;
            cp = (cp << 4) | static_cast<uint32_t>(n);
        }
        return true;
    }

    bool parse_num(JsonVal& out) {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        bool is_float = false;
        while (pos_ < s_.size() && isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            is_float = true;
            ++pos_;
            while (pos_ < s_.size() && isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        std::string sub = s_.substr(start, pos_ - start);
        out.type = JsonVal::Number;
        out.nval = strtod(sub.c_str(), nullptr);
        out.ival = is_float ? static_cast<int64_t>(out.nval) : strtoll(sub.c_str(), nullptr, 10);
        return true;
    }

    bool parse_arr(JsonVal& out, int depth) {
        ++pos_; // '['
        out.type = JsonVal::Array;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            JsonVal elem;
            if (!parse_val(elem, depth)) return false;
            out.aval.push_back(std::move(elem));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    bool parse_obj(JsonVal& out, int depth) {
        ++pos_; // '{'
        out.type = JsonVal::Object;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            skip_ws();
            std::string key;
            if (!parse_str(key)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            JsonVal val;
            if (!parse_val(val, depth)) return false;
            out.oval[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
        return false;
    }
};

// Same as parse_json(); on failure *err_pos is the byte offset near the error.
inline bool parse_json_pos(const std::string& s, JsonVal& out, size_t* err_pos);

inline bool parse_json(const std::string& s, JsonVal& out) {
    JsonParser p(s);
    return p.parse(out);
}

inline bool parse_json_pos(const std::string& s, JsonVal& out, size_t* err_pos) {
    JsonParser p(s);
    if (p.parse(out)) return true;
    if (err_pos) *err_pos = p.error_pos();
    return false;
}

// Adds "key":value as the last member of a JSON object string (value must already be valid JSON).
// Returns false and leaves obj untouched when obj is not a "{...}" string.
inline bool json_append_field(std::string& obj, const std::string& key, const std::string& json_value) {
    if (obj.size() < 2 || obj.front() != '{' || obj.back() != '}') return false;
    const bool empty = obj.find_first_not_of(" \t\r\n", 1) == obj.size() - 1;
    obj.insert(obj.size() - 1, std::string(empty ? "" : ",") + json_str(key) + ":" + json_value);
    return true;
}

// Spaced PS5 notification helper (avoids SceShellUI toast collisions)
inline void notify_toast(const std::string& msg) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last_ms = 0;
    pthread_mutex_lock(&mu);
    uint64_t now = monotonic_ms();
    if (last_ms != 0 && now - last_ms < 1200) {
        uint64_t wait_ms = 1200 - (now - last_ms);
        usleep(static_cast<useconds_t>(wait_ms * 1000));
    }
    ps5_notify_request req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", msg.c_str());
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
    last_ms = monotonic_ms();
    pthread_mutex_unlock(&mu);
}

struct MutexGuard {
    pthread_mutex_t* m;
    explicit MutexGuard(pthread_mutex_t* mu) : m(mu) { pthread_mutex_lock(m); }
    ~MutexGuard() { pthread_mutex_unlock(m); }
    MutexGuard(const MutexGuard&) = delete;
    MutexGuard& operator=(const MutexGuard&) = delete;
};

} // namespace ps5mod
