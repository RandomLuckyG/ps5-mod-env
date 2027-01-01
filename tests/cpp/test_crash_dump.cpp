// The kernel crash-dump parser, checked against two real dumps captured on a console (Stormboy, firmware 13.60,
// 2026-12-23): a SIGILL in a new game thread and a SYSTEM_XO_VIOLATION from a hook written into libkernel's
// execute-only text. Fixtures: tests/fixtures/klog_crash_*.txt
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "crash_dump.hpp"

using namespace ps5mod::crashdump;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

static std::string fixture_dir() {
    std::string f = __FILE__;
    size_t s = f.find_last_of("/\\");
    return (s == std::string::npos ? std::string(".") : f.substr(0, s)) + "/../fixtures/";
}

static std::vector<std::string> load(const char* name) {
    std::vector<std::string> out;
    std::ifstream in(fixture_dir() + name);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return out;
}

int main() {
    // --- SIGILL
    auto a = load("klog_crash_sigill.txt");
    CHECK(a.size() > 100);
    Dump d = parse_last_dump(a, 170);
    CHECK(d.found);
    CHECK(d.signo == 4 && d.signal_name == "SIGILL");
    CHECK(d.reason == "privileged instruction fault");
    CHECK(d.pid == 170 && d.proc_name == "eboot.bin" && d.thread_id == 102041);
    CHECK(d.rip() == 0x000000021038418bull);              // equals the ud2 address the plugin had logged
    uint64_t v = 0;
    CHECK(d.reg("rsp", v) && v == 0x00000007ee68bfc0ull);
    CHECK(d.reg("r8", v) && v == 0x2e);                   // "r8 : ..." has a space before the colon
    CHECK(d.reg("eflags", v) && v == 0x10202);
    CHECK(d.regs.size() == 28);                  // 16 general, rip, eflags and 10 last-branch registers (lbf, lbt, lb0..lb7)
    CHECK(!d.has_fault_addr);
    CHECK(d.backtrace.size() == 2 && d.backtrace[0] == 0x000000080000763dull && d.backtrace[1] == 0);
    CHECK(d.modules.size() > 20);
    const Module* m = d.module_of(0x400000);
    CHECK(m && m->path == "/app0/eboot.bin" && !m->execute_only);
    const Module* k = d.module_of(0x80000e020ull);
    CHECK(k && k->path.find("libkernel.sprx") != std::string::npos && k->execute_only);
    CHECK(d.module_of(0x21038418bull) == nullptr);        // plugin memory is in no module: a hint, not an error
    CHECK(parse_last_dump(a, 999).found == false);        // other process: no match

    // --- XO violation (exception code instead of a signal number), interleaved non-# line, fault address
    auto b = load("klog_crash_xo_violation.txt");
    Dump x = parse_last_dump(b, 157);
    CHECK(x.found);
    CHECK(x.signo == 0 && x.exception_code == 0xa0020328ull && x.exception_name == "SYSTEM_XO_VIOLATION");
    CHECK(x.thread_name == "UnityPreload" && x.pid == 157);
    CHECK(x.has_fault_addr && x.fault_addr == 0x000000080000e026ull);
    CHECK(x.fault_where.find("libkernel.sprx") != std::string::npos);
    CHECK(x.rip() == 0x000000080000e020ull);
    CHECK(x.backtrace.size() > 20 && x.backtrace.front() == 0x000000008003a2b6ull);   // "copyin:" line skipped
    const Module* km = x.module_of(x.fault_addr);
    CHECK(km && km->execute_only && km->path.find("libkernel.sprx") != std::string::npos);

    // --- two dumps in one log: the last one for the wanted pid wins
    std::vector<std::string> both = b;
    both.insert(both.end(), a.begin(), a.end());
    CHECK(parse_last_dump(both).pid == 170);
    CHECK(parse_last_dump(both, 157).pid == 157);
    CHECK(parse_last_dump(std::vector<std::string>{"nothing here", "# not a dump"}).found == false);
    CHECK(parse_last_dump(std::vector<std::string>{}).found == false);

    // --- what the log says about the end of a game, and the lines before a crash
    CHECK(speaks_of_fault("signal SIGSEGV") && speaks_of_fault("GPU_FAULT_PAGE_FAULT_ASYNC") && speaks_of_fault("page fault at 0x0"));
    CHECK(!speaks_of_fault("using the default profile") && !speaks_of_fault("SIGSEGV:       normal") && !speaks_of_fault(""));
    CHECK(speaks_of_fault("default handler: page fault"));
    const std::vector<std::string> log = {"old", "<118>[SceShellCore] FMEM   1.8/   4.2 X", "one", "two", "#",
                                          "# A user thread receives a fatal signal", "# signal: 4 (SIGILL)", "three", "GPU_FAULT", "after"};
    CHECK((lines_before(log, "# signal: 4 (SIGILL)", true, 2) == std::vector<std::string>{"one", "two"}));
    CHECK((lines_before(log, "GPU_FAULT", false, 2) == std::vector<std::string>{"# signal: 4 (SIGILL)", "three"}));   // an older dump does not count
    CHECK(lines_before(log, "GPU_FAULT", false, 100).size() == 6);
    CHECK(lines_before({}, "x", true, 5).empty());

    if (g_fail == 0) std::puts("ALL PASS");
    return g_fail ? 1 : 0;
}
