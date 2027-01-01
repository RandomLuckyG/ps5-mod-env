// Unit tests for src/pad_session.hpp. The log lines are from a console (firmware 13.60) with a changed user id.
#include "pad_session.hpp"
static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
using namespace ps5mod;

static std::string ev(const char* what, const char* dev, const char* user, int type = 22) {
    return std::string("<118>[Umm] processMbusEvent() event=DEVICE_") + what + " deviceId=" + dev + " deviceType=" + std::to_string(type) + " userId=" + user + "(1)";
}

int main() {
    PadDevices d;
    // a controller from before the daemon started is seen when a system app opens it; the second device is no controller
    d.feed("<118>[SceCdlgApp][Pss] Open Pad [0x0000000000030300, 0, 0]: ret=0x03040800");
    d.feed("<118>[SceCdlgApp][Pss] Open Pad [0x000000000002030e, 16, 0]: ret=0x03050801");
    d.feed("<118>[SceCdlgApp][Pss] Open Pad [0x0000000000099999, 0, 0]: ret=0x80920007");
    d.feed("<118>[SceShellUI][Pss] Close Pad [0x03020401]: ret=0x00000000");
    CHECK(d.all().size() == 1 && d.all().count(0x30300));
    CHECK(d.arrivals() == 0);
    // the virtual pad arrives and gets the user
    const size_t before = d.arrivals();
    d.feed(ev("ADDED", "0x5030d", "0x0"));
    d.feed("<118>[CIM]  Pad    deviceId        userId    main  sub    padHandle  vpadDeviceId isCoPilot");
    d.feed("<118>[CIM] [0] 0x000000000005030d 0x1000abcd   1   22  52494848    0x00000000    0");
    d.feed("<118>[CIM] [1] 0xffffffffffffffff 0xffffffff  -1   -1        -1    0x00000000    0");
    CHECK(d.all().size() == 2 && d.all().at(0x5030d) == 0x1000abcd);
    CHECK(d.others(0x5030d, 0x1000abcd) == std::vector<uint64_t>{0x30300});
    CHECK(d.arrived_since(before, 0x5030d) == 0);
    d.feed(ev("REMOVED", "0x30300", "0x1000abcd"));
    CHECK(d.others(0x5030d, 0x1000abcd).empty());
    CHECK(d.removed(0x30300) && !d.removed(0x5030d) && !d.removed(0x1));
    // a second player's controller is left alone; audio devices are not controllers
    d.feed(ev("ADDED", "0x60301", "0x0"));
    d.feed(ev("OWNER_CHANGED", "0x60301", "0x1000ffff"));
    d.feed(ev("ADDED", "0x77777", "0x0", 7));
    d.feed(ev("STATUS_UPDATED", "0x88888", "0x0"));
    CHECK(d.others(0x5030d, 0x1000abcd).empty() && d.all().size() == 2);
    d.feed("");
    d.feed("<118>[CIM] [0]");
    d.feed("Open Pad [0x");
    CHECK(d.all().size() == 2);

    // rules
    PadDevices e;
    PadSession s;
    const uint64_t t = 1000;
    CHECK(s.check_open("a", false, t).empty() && !s.active());
    CHECK(s.check_use("", t).empty());                       // nobody owns it: old clients work as before
    s.opened("a", false, false, 0x10, e.arrivals(), t);
    CHECK(s.check_use("b", t) == "E_BUSY" && s.check_use("", t) == "E_BUSY" && s.check_use("a", t).empty());
    CHECK(s.check_open("b", false, t) == "E_BUSY");
    e.feed(ev("ADDED", "0x20", "0x0"));
    CHECK(!s.user_returned(e));                              // no takeover: both controllers may be connected
    CHECK(!s.idle(t + PadSession::kIdleMs - 1) && s.idle(t + PadSession::kIdleMs));
    s.closed();
    CHECK(s.check_use("b", t).empty() && !s.idle(t * 1000000));
    s.opened("", false, false, 0x10, e.arrivals(), t);
    CHECK(!s.idle(t * 1000000));                             // a plain open stays open, as in older versions
    s.closed();
    // a pad opened for a screenshot ends by itself; one that was open before is left as it was
    s.opened("", false, true, 0x10, e.arrivals(), t);
    CHECK(s.idle(t + PadSession::kIdleMs));
    s.closed();
    s.opened("", false, false, 0x10, e.arrivals(), t);
    s.opened("", false, true, 0x10, e.arrivals(), t);
    CHECK(!s.idle(t + PadSession::kIdleMs));
    s.closed();
    // takeover: the person always wins
    s.opened("", true, false, 0x30, e.arrivals(), t);
    e.feed(ev("ADDED", "0x30", "0x0"));
    CHECK(!s.user_returned(e));                              // our own device
    s.opened("", false, false, 0x30, e.arrivals(), t);              // a second open of the same pad keeps the takeover
    CHECK(s.takeover());
    e.feed(ev("ADDED", "0x40", "0x0"));
    CHECK(s.user_returned(e));
    s.give_to_user(t);
    CHECK(!s.active() && s.check_use("", t) == "E_USER_HAS_PAD" && s.check_open("", false, t) == "E_USER_HAS_PAD");
    CHECK(s.check_open("", true, t).empty());
    CHECK(s.check_open("", false, t + PadSession::kUserHoldMs).empty());
    s.forget_user();
    CHECK(s.check_use("", t).empty());
    printf("test_pad_session: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
