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
    CHECK(format_text(none, {{"a", "PASS", ""}}).find("nothing failed") != std::string::npos);
    std::vector<Check> longd = {{"x", "PASS", std::string(500, 'a')}};
    CHECK(format_text(i, longd).find(std::string(201, 'a')) == std::string::npos);  // cut at 200
    std::vector<Check> fx = {{"remote call", "FAIL", "E_PTRACE", "kstuff missing"}, {"other", "FAIL", "x", ""}, {"fine", "PASS", "", "ignored"}};
    std::string ft = format_text(i, fx);
    CHECK(ft.find("-> likely cause: kstuff missing") != std::string::npos);
    CHECK(ft.find("PROBLEMS ON THIS FIRMWARE") != std::string::npos);
    CHECK(ft.find("1. remote call: kstuff missing") != std::string::npos);
    CHECK(ft.find("2. other: cause not known yet") != std::string::npos);
    CHECK(format_text(i, {{"fine", "PASS", ""}}).find("PROBLEMS") == std::string::npos);
    std::printf("fw_report OK\n");
    return 0;
}
