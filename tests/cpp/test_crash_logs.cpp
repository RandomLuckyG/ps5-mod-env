// Unit tests for the name rules of src/crash_logs.hpp (only folders made by the daemon may be deleted).
#include "crash_logs.hpp"
static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
using ps5mod::CrashLogs;

int main() {
    CHECK(CrashLogs::flat_name("/data/my_mod/log.txt") == "data_my_mod_log.txt");
    CHECK(CrashLogs::flat_name("/data/a b/../c") == "data_a_b_.._c");
    CHECK(CrashLogs::flat_name(std::string(500, 'x')).size() == 120);
    CHECK(CrashLogs::is_set_name("1798717166135_CUSA00001_crash"));
    for (const char* n : {"", "logs", "1798717166135", "1798717166135_", "_x", "a798717166135_CUSA00001_crash", "1798717166135_a/b", "123_CUSA00001_crash"})
        CHECK(!CrashLogs::is_set_name(n));
    CHECK(CrashLogs::good_title("") && CrashLogs::good_title("PPSA00001"));
    CHECK(!CrashLogs::good_title("../x") && !CrashLogs::good_title("CUSA 1") && !CrashLogs::good_title(std::string(40, 'A')));
    printf("test_crash_logs: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
