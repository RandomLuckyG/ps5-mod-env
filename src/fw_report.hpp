#pragma once
// Pure parts of the on-console firmware check (firmware_check.cpp): decoding the firmware number and formatting the
// plain-text log that testers send back. Nothing here touches the console. The log never holds the console address or
// the PIN (they are never passed in).
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace ps5mod {
namespace fwreport {

struct Check {
    std::string name;
    std::string status;   // PASS, FAIL, SKIP or INFO
    std::string detail;
    Check(std::string n = "", std::string s = "", std::string d = "", std::string c = "")
        : name(std::move(n)), status(std::move(s)), detail(std::move(d)), cause(std::move(c)) {}
    std::string cause;    // the likely cause of a FAIL (filled in by the check, empty otherwise)
};

struct Info {
    std::string fw_raw;      // "0x13600007"
    std::string fw;          // "13.60"
    std::string version;     // daemon version
    std::string flavor;      // "release" / "tester"
    std::string when;        // "2026-12-23 20:06"
    std::string game;        // title id of the game the second part ran on, "" when none
    std::string game_kind;   // "PS4 (CUSA)" / "PS5 (PPSA)" / ""
};

// kernel_get_fw_version(): 0xMMmm.... with BCD digits, the low 16 bits are not part of the version (0x13600007 = 13.60).
inline std::string decode_fw(uint32_t v) {
    char b[16];
    unsigned major = (v >> 24) & 0xFF, minor = (v >> 16) & 0xFF;
    if (v == 0) return "unknown";
    auto bcd = [](unsigned x) { return (x >> 4) < 10 && (x & 15) < 10; };
    if (!bcd(major) || !bcd(minor)) return "unknown";
    snprintf(b, sizeof(b), "%x.%02x", major, minor);
    return b;
}

struct Counts { int pass = 0, fail = 0, skip = 0; };

inline Counts count(const std::vector<Check>& c) {
    Counts n;
    for (const auto& x : c) {
        if (x.status == "PASS") ++n.pass;
        else if (x.status == "FAIL") ++n.fail;
        else if (x.status == "SKIP") ++n.skip;
    }
    return n;
}

inline std::string summary(const std::vector<Check>& c) {
    Counts n = count(c);
    return std::to_string(n.pass) + " passed, " + std::to_string(n.fail) + " failed, " + std::to_string(n.skip) + " skipped";
}

// One line per check, a header, the verdict and what to send. Details are cut at 200 characters and newlines removed.
inline std::string format_text(const Info& i, const std::vector<Check>& checks) {
    std::string t = "ps5_mod_env firmware check\n";
    t += "firmware : " + i.fw + " (raw " + i.fw_raw + ")\n";
    t += "daemon   : " + i.version + " (" + i.flavor + " build)\n";
    t += "date     : " + i.when + "\n";
    t += "game     : " + (i.game.empty() ? std::string("none running (the game part was not run)") : i.game + " " + i.game_kind) + "\n\n";
    for (const auto& c : checks) {
        std::string d = c.detail;
        for (char& ch : d) if (ch == '\n' || ch == '\r') ch = ' ';
        if (d.size() > 200) d = d.substr(0, 200);
        std::string st = c.status;
        while (st.size() < 4) st += ' ';
        t += "[" + st + "] " + c.name + (d.empty() ? "" : " : " + d) + "\n";
        if (c.status == "FAIL" && !c.cause.empty()) t += "       -> likely cause: " + c.cause + "\n";
    }
    Counts n = count(checks);
    t += "\nRESULT: " + summary(checks) + (n.fail == 0 ? " - nothing failed.\n" : " - SOME CHECKS FAILED.\n");
    if (n.fail) {
        t += "\nPROBLEMS ON THIS FIRMWARE AND THEIR LIKELY CAUSE\n";
        int k = 0;
        for (const auto& c : checks)
            if (c.status == "FAIL") t += std::to_string(++k) + ". " + c.name + ": " + (c.cause.empty() ? "cause not known yet - please send this log." : c.cause) + "\n";
    }
    if (i.game.empty()) t += "Start one game and run the check again (or wait for the second toast) to include the game part.\n";
    t += "Please send this file with the exact firmware version, the jailbreak and the kstuff version you use.\n";
    return t;
}

}  // namespace fwreport
}  // namespace ps5mod
