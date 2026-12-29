#include <cstdio>
#include <cstdlib>

#include "../../src/fw_report.hpp"

using namespace ps5mod::fwreport;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

int main() {
    CHECK(decode_fw(0x13600007) == "13.60");      // the low 16 bits are not part of the version
    CHECK(decode_fw(0x14220000) == "14.22");
    CHECK(decode_fw(0x01000000) == "1.00");
    CHECK(decode_fw(0x08000000) == "8.00");
    CHECK(decode_fw(0) == "unknown");
    CHECK(decode_fw(0xAA000000) == "unknown");     // not BCD
    CHECK(decode_fw(0x1B600000) == "unknown");

    std::vector<Check> c = {{"kernel memory path", "PASS", "16 bytes"}, {"remote call", "FAIL", "E_PTRACE\nline2"},
                            {"dump", "SKIP", ""}, {"libkernel text", "INFO", "execute-only"}};
    CHECK(summary(c) == "1 passed, 1 failed, 1 skipped");
    Info i{"0x12400000", "12.40", "1.2.0", "tester", "2026-12-23 20:06", "PPSA1", "PS5 (PPSA)"};
    std::string t = format_text(i, c);
    CHECK(t.find("firmware : 12.40 (raw 0x12400000)") != std::string::npos);
    CHECK(t.find("daemon   : 1.2.0 (tester build)") != std::string::npos);
    CHECK(t.find("[PASS] kernel memory path : 16 bytes") != std::string::npos);
    CHECK(t.find("[FAIL] remote call : E_PTRACE line2") != std::string::npos);   // newline removed
    CHECK(t.find("[SKIP] dump\n") != std::string::npos);
    CHECK(t.find("[INFO] libkernel text : execute-only") != std::string::npos);
    CHECK(t.find("SOME CHECKS FAILED") != std::string::npos);
    CHECK(t.find("Start one game") == std::string::npos);                          // a game ran: no hint
    Info none = i; none.game.clear();
    CHECK(format_text(none, {{"a", "PASS", ""}}).find("Start one game") != std::string::npos);
    CHECK(format_text(none, {{"a", "PASS", ""}}).find("PART 1 OK, GAME PART NOT RUN") != std::string::npos);
    std::vector<Check> longd = {{"x", "PASS", std::string(500, 'a')}};
    CHECK(format_text(i, longd).find(std::string(201, 'a')) == std::string::npos);  // cut at 200
    std::vector<Check> fx = {{"remote call", "FAIL", "E_PTRACE", "kstuff missing"}, {"other", "FAIL", "x", ""}, {"fine", "PASS", "", "ignored"}};
    std::string ft = format_text(i, fx);
    CHECK(ft.find("-> likely cause: kstuff missing") != std::string::npos);
    CHECK(ft.find("PROBLEMS ON THIS FIRMWARE") != std::string::npos);
    CHECK(ft.find("1. remote call: kstuff missing") != std::string::npos);
    CHECK(ft.find("2. other: cause not known yet") != std::string::npos);
    CHECK(format_text(i, {{"fine", "PASS", ""}}).find("PROBLEMS") == std::string::npos);
    // --- the four states: toast and RESULT line ---
    Info fw12 = i; fw12.fw = "12.00"; fw12.game = "PPSA1";
    Info nog = fw12; nog.game.clear();
    const std::string url = "github.com/RandomLuckyG/ps5-mod-env/issues";
    std::vector<Check> okc = {{"a", "PASS", ""}, {"b", "PASS", ""}, {"i", "INFO", "x"}};
    // 1: no game, nothing failed -> part 1 OK, start a game; never "ALL TESTS PASSED"
    CHECK(toast_text(nog, okc) == "Part 1 of 2 OK (FW 12.00). NOW START ANY GAME and wait 30 seconds.");
    CHECK(result_line(okc, false).find("RESULT: 2 passed, 0 failed, 0 skipped - PART 1 OK, GAME PART NOT RUN") == 0);
    CHECK(result_line(okc, false).find("ALL TESTS PASSED") == std::string::npos);
    CHECK(format_text(nog, okc).find("ALL TESTS PASSED") == std::string::npos);
    CHECK(outcome_of(okc, false) == Outcome::PartOneOk);
    // 2: game ran, 0 failed, 0 skipped -> all passed
    CHECK(toast_text(fw12, okc) == "ALL TESTS PASSED (FW 12.00). Please report it: " + url);
    CHECK(result_line(okc, true) == "RESULT: 2 passed, 0 failed, 0 skipped - ALL TESTS PASSED.");
    CHECK(format_text(fw12, okc).find("ALL TESTS PASSED.") != std::string::npos);
    CHECK(format_text(fw12, okc).find("report it at " + url) != std::string::npos);
    // 3: failures: counts, first two names, "+N more", the issues address
    std::vector<Check> f1 = {{"a", "PASS", ""}, {"remote call", "FAIL", "x"}};
    CHECK(toast_text(fw12, f1) == "FW 12.00: 1/2 passed. FAILED: remote call. Report: " + url + ".");
    std::vector<Check> f2 = {{"a", "PASS", ""}, {"x1", "FAIL", ""}, {"x2", "FAIL", ""}};
    CHECK(toast_text(fw12, f2) == "FW 12.00: 1/3 passed. FAILED: x1, x2. Report: " + url + ".");
    std::vector<Check> f4 = {{"a", "PASS", ""}, {"x1", "FAIL", ""}, {"x2", "FAIL", ""}, {"x3", "FAIL", ""}, {"x4", "FAIL", ""}, {"s", "SKIP", ""}};
    CHECK(toast_text(fw12, f4) == "FW 12.00: 1/6 passed. FAILED: x1, x2 +2 more. Report: " + url + ".");
    CHECK(result_line(f4, true).find("1 passed, 4 failed, 1 skipped - SOME CHECKS FAILED.") != std::string::npos);
    // 3b: failure and no game: also ask to start one
    CHECK(toast_text(nog, f1) == "FW 12.00: 1/2 passed. FAILED: remote call. Report: " + url + ". Also start any game and wait 30 seconds.");
    CHECK(result_line(f1, false).find("SOME CHECKS FAILED") != std::string::npos);
    // 4: 0 failed but something skipped, game ran -> incomplete, not passed
    std::vector<Check> sk = {{"a", "PASS", ""}, {"b", "PASS", ""}, {"s", "SKIP", "needs the remote call"}};
    CHECK(toast_text(fw12, sk) == "INCOMPLETE, NOT A PASS (FW 12.00): 2/3 passed, 1 skipped. Please report it: " + url);
    CHECK(result_line(sk, true) == "RESULT: 2 passed, 0 failed, 1 skipped - INCOMPLETE, NOT A FULL PASS (some checks were skipped).");
    CHECK(toast_text(fw12, sk).find("ALL TESTS PASSED") == std::string::npos);
    CHECK(result_line(sk, true).find("ALL TESTS PASSED") == std::string::npos);
    CHECK(outcome_of(sk, true) == Outcome::Incomplete);
    CHECK(outcome_of(f1, false) == Outcome::Failed);
    // the texts never carry an address or a PIN: they only use what is passed in
    CHECK(toast_text(fw12, f4).find("192.") == std::string::npos && toast_text(fw12, f4).find("PIN") == std::string::npos);
    std::printf("fw_report OK\n");
    return 0;
}
