// Host-side tests for the filesystem write whitelist (src/path_policy.hpp).
//   g++ -std=c++17 -Isrc tests/cpp/test_path_policy.cpp -o build/test_path_policy && build/test_path_policy
#include "path_policy.hpp"

#include <stdio.h>

using namespace ps5mod::path_policy;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static bool W(const std::string& p) {
    std::string c, e;
    return write_allowed(p, c, e);
}
static std::string C(const std::string& p) {
    std::string c;
    return canonicalize(p, c) ? c : "<rejected>";
}

int main() {
    // canonicalization
    CHECK(C("/") == "/");
    CHECK(C("//data///x//") == "/data/x");
    CHECK(C("/data/./a/../b") == "/data/b");
    CHECK(C("/data/..") == "/");
    CHECK(C("/..") == "<rejected>");
    CHECK(C("/data/../../etc") == "<rejected>");
    CHECK(C("data/x") == "<rejected>");
    CHECK(C("") == "<rejected>");
    CHECK(C("/data\\x") == "<rejected>");
    CHECK(C(std::string("/data/a\0b", 9)) == "<rejected>");

    // allowed writes
    CHECK(W("/data"));
    CHECK(W("/data/ps5_mod_env/config.json"));
    CHECK(W("/mnt/usb0"));
    CHECK(W("/mnt/usb0/games/x.pkg"));
    CHECK(W("/data/a/../b"));

    // traversal tricks that must not escape the whitelist
    CHECK(!W("/data/../system/x"));
    CHECK(!W("/data/../etc/passwd"));
    CHECK(!W("/mnt/usb0/../usb1/x"));
    CHECK(!W("/mnt/usb0/../../system"));

    // prefix confusion: sibling directories sharing a name prefix
    CHECK(!W("/data2/x"));
    CHECK(!W("/database"));
    CHECK(!W("/mnt/usb01/x"));
    CHECK(!W("/mnt/usb1/x"));
    CHECK(!W("/mnt"));

    // hard-blocked system areas and everything else outside the whitelist
    for (const char* p : {"/system", "/system/x", "/system_ex/y", "/preinst/a", "/preinst2/a",
                          "/dev/klog", "/update/x", "/user/home", "/", "/tmp/x", "/etc/hosts"})
        CHECK(!W(p));

    // relative / malformed
    CHECK(!W("data/x"));
    CHECK(!W(""));
    CHECK(!W("/data\\..\\system"));

    // reads accept any canonical absolute path but still reject traversal above root
    std::string c, e;
    CHECK(read_allowed("/system/x", c, e) && c == "/system/x");
    CHECK(!read_allowed("/../x", c, e));
    CHECK(!read_allowed("rel", c, e));

    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
