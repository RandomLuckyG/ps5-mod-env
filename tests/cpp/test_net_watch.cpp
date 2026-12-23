#include <cstdio>
#include <cstdlib>

#include "../../src/net_watch.hpp"

using namespace ps5mod;
using V = std::vector<std::string>;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

int main() {
    CHECK(normalize_addresses({"127.0.0.1", "", "0.0.0.0"}).empty());
    CHECK((normalize_addresses({"192.168.1.9", "10.0.0.2", "192.168.1.9", "127.0.0.1"}) == V{"10.0.0.2", "192.168.1.9"}));

    {   // steady network, daemon answering: never refreshes
        NetWatch w;
        int64_t t = 1000;
        for (int i = 0; i < 100; ++i, t += 2000) CHECK(!w.tick({"192.0.2.10"}, true, t));
    }
    {   // another network: refresh once the new address has been stable for two ticks, then quiet again
        NetWatch w;
        int64_t t = 1000;
        CHECK(!w.tick({"192.0.2.10"}, true, t));
        t += 2000; CHECK(!w.tick({"198.51.100.7"}, true, t));      // just appeared
        t += 2000; CHECK(!w.tick({"198.51.100.7"}, true, t));      // settle count 1
        t += 2000; CHECK(w.tick({"198.51.100.7"}, true, t));       // settled: refresh now
        for (int i = 0; i < 20; ++i) { t += 2000; CHECK(!w.tick({"198.51.100.7"}, true, t)); }
        CHECK((w.applied() == V{"198.51.100.7"}));
    }
    {   // network gone and back (same address): refresh when it returns
        NetWatch w;
        int64_t t = 1000;
        CHECK(!w.tick({"192.0.2.10"}, true, t));
        for (int i = 0; i < 5; ++i) { t += 2000; CHECK(!w.tick({}, false, t)); }   // offline: nothing to refresh on
        t += 2000; CHECK(w.tick({"192.0.2.10"}, false, t));
        for (int i = 0; i < 10; ++i) { t += 2000; CHECK(!w.tick({"192.0.2.10"}, true, t)); }
    }
    {   // flapping address list never refreshes until it holds still
        NetWatch w;
        int64_t t = 1000;
        CHECK(!w.tick({"10.0.0.1"}, true, t));
        for (int i = 0; i < 6; ++i) { t += 2000; CHECK(!w.tick({i % 2 ? "10.0.0.2" : "10.0.0.3"}, true, t)); }
    }
    {   // daemon stops answering on its own port: refresh after 3 failed probes, not after 2
        NetWatch w;
        int64_t t = 1000;
        CHECK(!w.tick({"10.0.0.1"}, true, t));
        t += 2000; CHECK(!w.tick({"10.0.0.1"}, false, t));
        t += 2000; CHECK(!w.tick({"10.0.0.1"}, false, t));
        t += 2000; CHECK(w.tick({"10.0.0.1"}, false, t));
        // a probe that keeps failing cannot cause a refresh storm: at most one per 10 s
        t += 2000; CHECK(!w.tick({"10.0.0.1"}, false, t));
        t += 2000; CHECK(!w.tick({"10.0.0.1"}, false, t));
        t += 2000; CHECK(!w.tick({"10.0.0.1"}, false, t));
        t += 4000; CHECK(w.tick({"10.0.0.1"}, false, t));
    }
    {   // one failed probe among good ones is ignored
        NetWatch w;
        int64_t t = 1000;
        CHECK(!w.tick({"10.0.0.1"}, true, t));
        for (int i = 0; i < 10; ++i) { t += 2000; CHECK(!w.tick({"10.0.0.1"}, i % 2 == 0, t)); }
    }
    std::printf("net_watch OK\n");
    return 0;
}
