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

// Where testers report. Shown in the toast and in the log; no console address or PIN ever goes into either.
constexpr const char* kIssuesUrl = "github.com/RandomLuckyG/ps5-mod-env/issues";

inline std::string total_of(const Counts& n) { return std::to_string(n.pass + n.fail + n.skip); }

// The four states a check run can end in. "Game part ran" means a game was running, so part 2 was part of the run.
enum class Outcome { PartOneOk, AllPassed, Failed, Incomplete };

inline Outcome outcome_of(const std::vector<Check>& c, bool game_ran) {
    Counts n = count(c);
    if (n.fail > 0) return Outcome::Failed;
    if (!game_ran) return Outcome::PartOneOk;      // never a pass: part 2 did not run
    if (n.skip > 0) return Outcome::Incomplete;
    return Outcome::AllPassed;
}

// The RESULT line of the log. Keeps the counts and says plainly which of the four states this is.
inline std::string result_line(const std::vector<Check>& c, bool game_ran) {
    std::string r = "RESULT: " + summary(c) + " - ";
    switch (outcome_of(c, game_ran)) {
        case Outcome::Failed: return r + "SOME CHECKS FAILED.";
        case Outcome::PartOneOk: return r + "PART 1 OK, GAME PART NOT RUN (start any game and run the check again).";
        case Outcome::Incomplete: return r + "INCOMPLETE, NOT A FULL PASS (some checks were skipped).";
        case Outcome::AllPassed: return r + "ALL TESTS PASSED.";
    }
    return r;
}

// The on-screen toast: short, the action first, nothing but firmware, counts, check names and the issues address.
inline std::string toast_text(const Info& i, const std::vector<Check>& c) {
    const bool game_ran = !i.game.empty();
    const Counts n = count(c);
    const std::string fw = "FW " + i.fw;
    switch (outcome_of(c, game_ran)) {
        case Outcome::PartOneOk:
            return "Part 1 of 2 OK (" + fw + "). NOW START ANY GAME and wait 30 seconds.";
        case Outcome::AllPassed:
            return "ALL TESTS PASSED (" + fw + "). Please report it: " + kIssuesUrl;
        case Outcome::Incomplete:
            return "INCOMPLETE, NOT A PASS (" + fw + "): " + std::to_string(n.pass) + "/" + total_of(n) + " passed, " +
                   std::to_string(n.skip) + " skipped. Please report it: " + kIssuesUrl;
        case Outcome::Failed: break;
    }
    std::string t = fw + ": " + std::to_string(n.pass) + "/" + total_of(n) + " passed. FAILED: ";
    int shown = 0;
    for (const auto& x : c) {
        if (x.status != "FAIL") continue;
        if (shown < 2) t += (shown ? ", " : "") + x.name;
        ++shown;
    }
    if (shown > 2) t += " +" + std::to_string(shown - 2) + " more";
    t += ". Report: " + std::string(kIssuesUrl) + ".";
    if (!game_ran) t += " Also start any game and wait 30 seconds.";
    return t;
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
    t += "\n" + result_line(checks, !i.game.empty()) + "\n";
    if (n.fail) {
        t += "\nPROBLEMS ON THIS FIRMWARE AND THEIR LIKELY CAUSE\n";
        int k = 0;
        for (const auto& c : checks)
            if (c.status == "FAIL") t += std::to_string(++k) + ". " + c.name + ": " + (c.cause.empty() ? "cause not known yet - please send this log." : c.cause) + "\n";
    }
    if (i.game.empty()) t += "Start one game and wait 30 seconds (or run the check again) to include the game part.\n";
    t += std::string("Please report it at ") + kIssuesUrl + " with this log, the exact firmware version, the jailbreak and the kstuff version you use.\n";
    return t;
}

}  // namespace fwreport
}  // namespace ps5mod
