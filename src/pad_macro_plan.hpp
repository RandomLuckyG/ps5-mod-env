#pragma once

// Pad macros (POST /pad/macro): turns the JSON step list into a flat, checked plan. Pure logic, unit-tested on a PC
// (tests/cpp/test_pad_macro.cpp); pad_macro.cpp runs the plan.

#include "common.hpp"
#include "log_tail.hpp"

namespace ps5mod {
namespace padmacro {

constexpr size_t kMaxSteps = 1000;                       // after repeats are written out
constexpr int kMaxNesting = 4;
constexpr uint64_t kMaxTotalMs = 60ULL * 60 * 1000;      // worst case of all steps together
constexpr uint64_t kMaxHoldMs = 3000;                    // the pad code never holds longer
constexpr uint64_t kMaxSleepMs = 10ULL * 60 * 1000;
constexpr uint64_t kMaxWaitMs = 20ULL * 60 * 1000;
constexpr size_t kMaxShots = 20;
constexpr uint64_t kShotMs = 8000;                       // worst case of one screenshot

enum class Kind { Press, Sleep, WaitLog, Shot };

struct Step {
    Kind kind = Kind::Sleep;
    std::string label;               // for the result: "press cross", "sleep 800", ...
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128;
    uint32_t ms = 0;                 // hold, sleep or timeout
    std::string path, match;
    bool from_previous = false;      // wait_log also sees lines written during the step before it
    std::string name;
};

inline const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Press: return "press";
        case Kind::Sleep: return "sleep";
        case Kind::WaitLog: return "wait_log";
        case Kind::Shot: return "shot";
    }
    return "";
}

constexpr uint32_t kPsButton = 0x10000;                  // leaves the game: a macro may not press it
constexpr uint32_t kAllButtons = 0x10FFFF & ~kPsButton;

inline bool button_mask(const std::string& name, uint32_t& mask) {
    static const struct { const char* n; uint32_t m; } kTable[] = {
        {"create", 0x1}, {"share", 0x1}, {"l3", 0x2}, {"r3", 0x4}, {"options", 0x8},
        {"up", 0x10}, {"right", 0x20}, {"down", 0x40}, {"left", 0x80},
        {"l2", 0x100}, {"r2", 0x200}, {"l1", 0x400}, {"r1", 0x800},
        {"triangle", 0x1000}, {"circle", 0x2000}, {"cross", 0x4000}, {"square", 0x8000},
        {"touchpad", 0x100000},
    };
    for (const auto& e : kTable) {
        if (name == e.n) { mask = e.m; return true; }
    }
    return false;
}

// "cross", "l3+r3" (any case, spaces allowed) or a bit mask as in /pad/inject.
inline bool parse_buttons(const JsonVal& v, uint32_t& mask, std::string& label, std::string& err) {
    if (v.type == JsonVal::Number) {
        if (v.ival < 0 || (static_cast<uint64_t>(v.ival) & ~static_cast<uint64_t>(kAllButtons)) != 0) {
            err = "button mask has unknown bits (or the PS button, which a macro may not press)";
            return false;
        }
        mask = static_cast<uint32_t>(v.ival);
        label = hex_u64(mask);
        return true;
    }
    if (v.type != JsonVal::String) { err = "buttons must be a name such as \"cross\" or \"l3+r3\", or a bit mask"; return false; }
    mask = 0;
    std::string cur;
    label.clear();
    for (size_t i = 0; i <= v.sval.size(); ++i) {
        const char c = i < v.sval.size() ? v.sval[i] : '+';
        if (c == ' ') continue;
        if (c != '+') { cur.push_back(static_cast<char>(tolower(static_cast<unsigned char>(c)))); continue; }
        uint32_t m = 0;
        if (!button_mask(cur, m)) { err = "unknown button \"" + cur + "\""; return false; }
        mask |= m;
        label += (label.empty() ? "" : "+") + cur;
        cur.clear();
    }
    return true;
}

// Names become file names on the console.
inline bool safe_name(const std::string& s) {
    if (s.empty() || s.size() > 40) return false;
    for (char c : s) {
        if (!isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') return false;
    }
    return true;
}

inline bool ranged(const JsonVal& v, uint64_t lo, uint64_t hi, uint64_t& out) {
    if (v.type != JsonVal::Number || v.ival < 0) return false;
    out = static_cast<uint64_t>(v.ival);
    return out >= lo && out <= hi;
}

struct Plan {
    std::vector<Step> steps;
    uint64_t worst_ms = 0;
    size_t shots = 0;
};

inline bool add_steps(const JsonVal& arr, const std::string& where, int depth, Plan& out, std::string& err) {
    if (arr.type != JsonVal::Array || arr.aval.empty()) { err = where + ": a non-empty list of steps is required"; return false; }
    if (depth > kMaxNesting) { err = where + ": repeat is nested too deeply"; return false; }
    for (size_t i = 0; i < arr.aval.size(); ++i) {
        const JsonVal& j = arr.aval[i];
        const std::string at = where + "[" + std::to_string(i) + "]";
        if (j.type != JsonVal::Object) { err = at + ": a step is an object"; return false; }
        int actions = 0;
        for (const char* k : {"press", "sleep", "wait_log", "shot", "repeat"}) actions += j.has(k) ? 1 : 0;
        if (actions != 1) { err = at + ": exactly one of press, sleep, wait_log, shot, repeat is required"; return false; }

        if (const JsonVal* r = j.get("repeat")) {
            uint64_t times = 0;
            const JsonVal* t = r->get("times");
            const JsonVal* s = r->get("steps");
            if (!t || !ranged(*t, 1, kMaxSteps, times)) { err = at + ": repeat.times must be 1 to " + std::to_string(kMaxSteps); return false; }
            if (!s) { err = at + ": repeat.steps is required"; return false; }
            for (uint64_t n = 0; n < times; ++n) {
                if (!add_steps(*s, at + ".repeat.steps", depth + 1, out, err)) return false;
            }
            continue;
        }

        Step st;
        uint64_t n = 0;
        uint64_t cost = 0;
        if (const JsonVal* p = j.get("press")) {
            st.kind = Kind::Press;
            // {"press": "cross", "hold_ms": 200} or {"press": {"buttons": "cross", "hold_ms": 200}}
            const JsonVal& f = p->type == JsonVal::Object ? *p : j;
            const JsonVal* b = p->type == JsonVal::Object ? p->get("buttons") : p;
            std::string label, berr;
            if (b && !parse_buttons(*b, st.buttons, label, berr)) { err = at + ": " + berr; return false; }
            n = 100;
            if (const JsonVal* h = f.get("hold_ms")) {
                if (!ranged(*h, 1, kMaxHoldMs, n)) { err = at + ": hold_ms must be 1 to " + std::to_string(kMaxHoldMs); return false; }
            }
            bool stick = false;
            const struct { const char* k; uint8_t* v; } axes[] = {{"lx", &st.lx}, {"ly", &st.ly}, {"rx", &st.rx}, {"ry", &st.ry}};
            for (const auto& a : axes) {
                if (const JsonVal* x = f.get(a.k)) {
                    uint64_t av = 0;
                    if (!ranged(*x, 0, 255, av)) { err = at + ": " + a.k + " must be 0 to 255"; return false; }
                    *a.v = static_cast<uint8_t>(av);
                    stick = true;
                }
            }
            if (st.buttons == 0 && !stick) { err = at + ": press needs a button or a stick"; return false; }
            st.ms = static_cast<uint32_t>(n);
            st.label = "press " + (label.empty() ? std::string("stick") : label);
            cost = n;
        } else if (const JsonVal* s = j.get("sleep")) {
            st.kind = Kind::Sleep;
            const JsonVal* v = s->type == JsonVal::Object ? s->get("ms") : s;
            if (!v || !ranged(*v, 0, kMaxSleepMs, n)) { err = at + ": sleep must be 0 to " + std::to_string(kMaxSleepMs) + " ms"; return false; }
            st.ms = static_cast<uint32_t>(n);
            st.label = "sleep " + std::to_string(n);
            cost = n;
        } else if (const JsonVal* w = j.get("wait_log")) {
            st.kind = Kind::WaitLog;
            st.path = w->str("path");
            st.match = w->str("match");
            if (st.path.empty() || st.path[0] != '/') { err = at + ": wait_log.path must be an absolute path"; return false; }
            if (st.match.empty() || st.match.size() > 256) { err = at + ": wait_log.match must be 1 to 256 characters"; return false; }
            n = 30000;
            if (const JsonVal* t = w->get("timeout_ms")) {
                if (!ranged(*t, 1, kMaxWaitMs, n)) { err = at + ": wait_log.timeout_ms must be 1 to " + std::to_string(kMaxWaitMs); return false; }
            }
            const std::string from = w->str("from", "step");
            if (from != "step" && from != "previous_step") { err = at + ": wait_log.from is \"step\" or \"previous_step\""; return false; }
            st.from_previous = from == "previous_step";
            st.ms = static_cast<uint32_t>(n);
            st.label = "wait_log " + st.match;
            cost = n;
        } else if (const JsonVal* c = j.get("shot")) {
            st.kind = Kind::Shot;
            st.name = c->type == JsonVal::Object ? c->str("name") : c->sval;
            if (!safe_name(st.name)) { err = at + ": shot needs a name (letters, digits, _ and -, up to 40)"; return false; }
            if (++out.shots > kMaxShots) { err = at + ": more than " + std::to_string(kMaxShots) + " screenshots"; return false; }
            st.label = "shot " + st.name;
            cost = kShotMs;
        }
        out.worst_ms += cost;
        if (out.worst_ms > kMaxTotalMs) { err = at + ": the macro could run longer than " + std::to_string(kMaxTotalMs / 60000) + " minutes"; return false; }
        if (out.steps.size() >= kMaxSteps) { err = at + ": more than " + std::to_string(kMaxSteps) + " steps after repeats"; return false; }
        out.steps.push_back(std::move(st));
    }
    return true;
}

inline bool build_plan(const JsonVal& body, Plan& out, std::string& err) {
    const JsonVal* s = body.get("steps");
    if (!s) { err = "steps is required"; return false; }
    return add_steps(*s, "steps", 0, out, err);
}

}  // namespace padmacro
}  // namespace ps5mod
