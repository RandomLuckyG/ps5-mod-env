// Parser for the crash dump that the PS5 kernel writes to its log when a game thread dies.
//
// Real example (Stormboy, firmware 13.60), one klog line each, all starting with "# ":
//   # A user thread receives a fatal signal
//   # signal: 4 (SIGILL)                      or:  # exception: 0xa0020328 (SYSTEM_XO_VIOLATION)
//   # reason: privileged instruction fault
//   # thread ID: 102041 / # thread name: UnityPreload / # proc ID: 170 / # proc name: eboot.bin
//   # fault address: 000000080000e026 (xotext:"libkernel.sprx"+0xe026)     (only for some faults)
//   # registers:  "# rax: <hex>  rbx: <hex>" ... "# rip: <hex>  eflags: <hex>"
//   # backtrace:  "# <hex>" per frame (other klog lines may be interleaved)
//   # dynamic libraries: "# /path/module" followed by "#    text: <start>:<end> nsegs: 3" (or "xotext:")
// The older code looked for "rip=" and never matched this format, so crash reports had no address.
//
// Pure C++ (no console calls) so it is unit-tested on a PC with the captured dumps in tests/fixtures.
#ifndef PS5MOD_CRASH_DUMP_HPP
#define PS5MOD_CRASH_DUMP_HPP

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace ps5mod {
namespace crashdump {

struct Module {
    std::string path;
    uint64_t start = 0, end = 0;
    bool execute_only = false;
};

struct Dump {
    bool found = false;
    int signo = 0;                    // 0 when the kernel gave an "exception:" instead of a signal
    std::string signal_name;          // "SIGILL"
    uint64_t exception_code = 0;      // 0xa0020328
    std::string exception_name;       // "SYSTEM_XO_VIOLATION"
    std::string reason;
    long thread_id = 0;
    std::string thread_name;
    long pid = 0;
    std::string proc_name;
    bool has_fault_addr = false;
    uint64_t fault_addr = 0;
    std::string fault_where;          // text in parentheses after the fault address
    std::vector<std::pair<std::string, uint64_t>> regs;   // rax, rbx, ..., rip, eflags (in log order)
    std::vector<uint64_t> backtrace;
    std::vector<Module> modules;

    bool reg(const char* name, uint64_t& out) const {
        for (const auto& r : regs)
            if (r.first == name) { out = r.second; return true; }
        return false;
    }
    uint64_t rip() const { uint64_t v = 0; reg("rip", v); return v; }
    // The module whose mapped range holds `addr` (nullptr when none).
    const Module* module_of(uint64_t addr) const {
        for (const auto& m : modules)
            if (addr >= m.start && addr < m.end) return &m;
        return nullptr;
    }
};

inline bool starts_with(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }

inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

inline bool is_hex(const std::string& s) {
    if (s.empty() || s.size() > 16) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    return true;
}

// Fills `d` from one block of lines (the block starts at "# A user thread receives a fatal signal").
inline void parse_block(const std::vector<std::string>& lines, size_t from, size_t to, Dump& d) {
    enum { HEAD, REGS, BT, LIBS } sec = HEAD;
    Module cur;
    bool have_mod = false;
    auto flush_mod = [&] { if (have_mod && cur.end > cur.start) d.modules.push_back(cur); have_mod = false; cur = Module(); };
    for (size_t i = from; i < to; ++i) {
        const std::string& raw = lines[i];
        if (raw.empty() || raw[0] != '#') continue;                 // other klog lines can be interleaved
        std::string t = trim(raw.size() > 1 ? raw.substr(1) : std::string());
        if (t.empty()) continue;
        if (t == "registers:") { sec = REGS; continue; }
        if (t == "backtrace:") { sec = BT; continue; }
        if (t == "dynamic libraries:") { sec = LIBS; continue; }
        if (sec == HEAD) {
            if (starts_with(t, "signal:")) {
                d.signo = atoi(t.c_str() + 7);
                size_t p = t.find('('), q = t.find(')');
                if (p != std::string::npos && q != std::string::npos && q > p) d.signal_name = t.substr(p + 1, q - p - 1);
            } else if (starts_with(t, "exception:")) {
                d.exception_code = strtoull(trim(t.substr(10)).c_str(), nullptr, 16);
                size_t p = t.find('('), q = t.find(')');
                if (p != std::string::npos && q != std::string::npos && q > p) d.exception_name = t.substr(p + 1, q - p - 1);
            } else if (starts_with(t, "reason:")) d.reason = trim(t.substr(7));
            else if (starts_with(t, "thread ID:")) d.thread_id = atol(t.c_str() + 10);
            else if (starts_with(t, "thread name:")) d.thread_name = trim(t.substr(12));
            else if (starts_with(t, "proc ID:")) d.pid = atol(t.c_str() + 8);
            else if (starts_with(t, "proc name:")) d.proc_name = trim(t.substr(10));
            else if (starts_with(t, "fault address:")) {
                std::string v = trim(t.substr(14));
                size_t sp = v.find(' ');
                std::string hex = sp == std::string::npos ? v : v.substr(0, sp);
                if (is_hex(hex)) {
                    d.has_fault_addr = true;
                    d.fault_addr = strtoull(hex.c_str(), nullptr, 16);
                    if (sp != std::string::npos) d.fault_where = trim(v.substr(sp));
                }
            }
        } else if (sec == REGS) {
            // "rax: 0000000000000000  rbx: 0000000000000000"; "r8 : ..." has a space before the colon
            size_t pos = 0;
            while (pos < t.size()) {
                size_t colon = t.find(':', pos);
                if (colon == std::string::npos) break;
                std::string name = trim(t.substr(pos, colon - pos));
                size_t vs = colon + 1;
                while (vs < t.size() && t[vs] == ' ') ++vs;
                size_t ve = vs;
                while (ve < t.size() && t[ve] != ' ') ++ve;
                std::string val = t.substr(vs, ve - vs);
                if (!name.empty() && is_hex(val)) d.regs.emplace_back(name, strtoull(val.c_str(), nullptr, 16));
                pos = ve;
                while (pos < t.size() && t[pos] == ' ') ++pos;
            }
        } else if (sec == BT) {
            if (is_hex(t)) d.backtrace.push_back(strtoull(t.c_str(), nullptr, 16));
        } else {
            if (t[0] == '/') { flush_mod(); cur.path = t; have_mod = true; }
            else if (starts_with(t, "text:") || starts_with(t, "xotext:")) {
                cur.execute_only = t[0] == 'x';
                size_t c = t.find(':');
                std::string r = trim(t.substr(c + 1));
                size_t colon = r.find(':');
                size_t sp = r.find(' ');
                if (colon != std::string::npos) {
                    cur.start = strtoull(r.substr(0, colon).c_str(), nullptr, 16);
                    cur.end = strtoull(r.substr(colon + 1, sp == std::string::npos ? std::string::npos : sp - colon - 1).c_str(), nullptr, 16);
                }
            }
        }
    }
    flush_mod();
    d.found = d.signo != 0 || d.exception_code != 0 || !d.regs.empty();
}

// Finds the LAST dump in `lines` (oldest first). If want_pid > 0 only a dump of that process counts.
inline Dump parse_last_dump(const std::vector<std::string>& lines, long want_pid = 0) {
    const char* kHead = "# A user thread receives a fatal signal";
    std::vector<size_t> starts;
    for (size_t i = 0; i < lines.size(); ++i)
        if (starts_with(lines[i], kHead)) starts.push_back(i);
    for (size_t k = starts.size(); k-- > 0;) {
        size_t to = (k + 1 < starts.size()) ? starts[k + 1] : lines.size();
        Dump d;
        parse_block(lines, starts[k], to, d);
        if (d.found && (want_pid <= 0 || d.pid == want_pid)) return d;
    }
    return Dump();
}

// One line per process every few seconds; it pushes the interesting lines out of a short log tail.
inline bool is_noise(const std::string& line) { return line.find("[SceShellCore] FMEM") != std::string::npos; }

// Does a line in the log of an ended game speak of a fault? "default" and the table of signal handlers do not.
inline bool speaks_of_fault(const std::string& line) {
    std::string low = line;
    for (char& c : low) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    for (const char* k : {"sigsegv", "sigbus", "sigill"}) {
        size_t p = low.find(k);
        if (p == std::string::npos) continue;
        p = low.find_first_not_of(": \t", p + strlen(k));
        if (p != std::string::npos && (low.compare(p, 6, "normal") == 0 || low.compare(p, 8, "altstack") == 0)) return false;
        return true;
    }
    if (low.find("panic") != std::string::npos || low.find("rip=") != std::string::npos) return true;
    for (size_t p = low.find("fault"); p != std::string::npos; p = low.find("fault", p + 1))
        if (p < 2 || low.compare(p - 2, 2, "de") != 0) return true;
    return false;
}

// The last `max` useful lines before the crash: up to the start of the last dump (when this crash has
// one), or up to `trigger`.
inline std::vector<std::string> lines_before(const std::vector<std::string>& lines, const std::string& trigger, bool has_dump, size_t max) {
    size_t end = lines.size();
    for (size_t i = lines.size(); i-- > 0;) {
        if (has_dump ? starts_with(lines[i], "# A user thread receives a fatal signal") : lines[i] == trigger) { end = i; break; }
    }
    std::vector<std::string> out;
    for (size_t i = end; i-- > 0 && out.size() < max;)
        if (!is_noise(lines[i]) && trim(lines[i]) != "#") out.push_back(lines[i]);
    return std::vector<std::string>(out.rbegin(), out.rend());
}

}  // namespace crashdump
}  // namespace ps5mod

#endif
