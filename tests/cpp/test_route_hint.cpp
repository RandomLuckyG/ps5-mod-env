// Unit tests for src/route_hint.hpp with the daemon's real route list.
#include "route_hint.hpp"
#include <stdio.h>
static const char* const kRoutes[] = {
#include "route_list.inc"
};
static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::string first(const char* p) {
    const auto v = ps5mod::routehint::nearest(p, kRoutes, sizeof(kRoutes) / sizeof(kRoutes[0]));
    CHECK(v.size() <= 3);
    return v.empty() ? "" : v[0];
}

int main() {
    CHECK(ps5mod::routehint::edit_distance("kitten", "sitting") == 3);
    CHECK(first("/status") == "GET /console/status");
    CHECK(first("/fs/list").find(" /fs") != std::string::npos);
    CHECK(first("/console/info").find(" /console/") != std::string::npos);
    CHECK(first("/console/kill") == "POST /console/kill");        // asked with GET
    CHECK(first("/console/lanch") == "POST /console/launch");
    CHECK(first("/crash") == "GET /console/crash");
    CHECK(first("/zzzz/qqqq").empty());
    CHECK(first("").empty() && first("nothing").empty());
    CHECK(first(std::string(5000, '/').c_str()).empty());
    printf("test_route_hint: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
