// Unit tests for src/pad_macro_plan.hpp (checking and unrolling a macro).
#include "pad_macro_plan.hpp"
#include <stdio.h>
static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
extern "C" int sceKernelSendNotificationRequest(int, ps5_notify_request*, size_t, int) { return 0; }
using namespace ps5mod;
using namespace ps5mod::padmacro;

static bool plan(const std::string& json, Plan& p, std::string& err) {
    JsonVal v;
    p = Plan{};
    err.clear();
    if (!parse_json(json, v)) { err = "json"; return false; }
    return build_plan(v, p, err);
}
static bool bad(const std::string& steps, const char* why) {
    Plan p; std::string e;
    return !plan("{\"steps\":" + steps + "}", p, e) && e.find(why) != std::string::npos;
}

int main() {
    Plan p; std::string e;
    CHECK(plan(R"({"title_id":"CUSA00000","steps":[
        {"press":"cross","hold_ms":200},
        {"wait_log":{"path":"/data/app/app.log","match":"client state 13","timeout_ms":90000}},
        {"press":"L3 + R3","hold_ms":300},
        {"repeat":{"times":7,"steps":[{"press":"down","hold_ms":120},{"sleep":800}]}},
        {"shot":"before-select"}]})", p, e));
    CHECK(p.steps.size() == 3 + 14 + 1 && p.shots == 1);
    CHECK(p.steps[0].buttons == 0x4000 && p.steps[0].ms == 200 && p.steps[0].label == "press cross");
    CHECK(p.steps[1].kind == Kind::WaitLog && p.steps[1].ms == 90000 && !p.steps[1].from_previous);
    CHECK(p.steps[2].buttons == 6 && p.steps[2].label == "press l3+r3");
    CHECK(p.steps[3].buttons == 0x40 && p.steps[4].kind == Kind::Sleep && p.steps[4].ms == 800);
    CHECK(p.worst_ms == 200 + 90000 + 300 + 7 * 920 + kShotMs);

    CHECK(plan(R"({"steps":[{"press":{"buttons":16384,"hold_ms":50}},{"press":{"lx":0}},{"sleep":{"ms":5}},{"shot":{"name":"a"}}]})", p, e));
    CHECK(p.steps[0].buttons == 0x4000 && p.steps[1].buttons == 0 && p.steps[1].lx == 0 && p.steps[1].ly == 128 && p.steps[1].ms == 100);
    CHECK(plan(R"({"steps":[{"press":"cross"},{"wait_log":{"path":"/a","match":"x","from":"previous_step"}}]})", p, e) && p.steps[1].from_previous);

    CHECK(!plan("{}", p, e));
    CHECK(bad("[]", "non-empty"));
    CHECK(bad("[5]", "object"));
    CHECK(bad(R"([{"press":"cross","sleep":5}])", "exactly one"));
    CHECK(bad(R"([{"hold_ms":5}])", "exactly one"));
    CHECK(bad(R"([{"press":"ps"}])", "unknown button"));
    CHECK(bad(R"([{"press":65536}])", "PS button"));
    CHECK(bad(R"([{"press":-1}])", "bits"));
    CHECK(bad(R"([{"press":"cross+"}])", "unknown button"));
    CHECK(bad(R"([{"press":""}])", "unknown button"));
    CHECK(bad(R"([{"press":{}}])", "needs a button"));
    CHECK(bad(R"([{"press":"cross","hold_ms":99999}])", "hold_ms"));
    CHECK(bad(R"([{"press":"cross","lx":300}])", "lx"));
    CHECK(bad(R"([{"sleep":-5}])", "sleep"));
    CHECK(bad(R"([{"sleep":"5"}])", "sleep"));
    CHECK(bad(R"([{"wait_log":{"path":"a.log","match":"x"}}])", "absolute"));
    CHECK(bad(R"([{"wait_log":{"path":"/a"}}])", "match"));
    CHECK(bad(R"([{"wait_log":{"path":"/a","match":"x","from":"start"}}])", "from"));
    CHECK(bad(R"([{"shot":"../x"}])", "name"));
    CHECK(bad(R"([{"repeat":{"times":0,"steps":[{"sleep":1}]}}])", "times"));
    CHECK(bad(R"([{"repeat":{"times":2}}])", "steps is required"));
    CHECK(bad(R"([{"sleep":1},{"repeat":{"times":2,"steps":[{"sleep":1},{"press":"x"}]}}])", "steps[1].repeat.steps[1]"));
    CHECK(bad(R"([{"repeat":{"times":1000,"steps":[{"repeat":{"times":1000,"steps":[{"sleep":0}]}}]}}])", "after repeats"));
    CHECK(bad(R"([{"repeat":{"times":21,"steps":[{"shot":"a"}]}}])", "screenshots"));
    CHECK(bad(R"([{"repeat":{"times":10,"steps":[{"sleep":600000}]}}])", "longer than"));
    std::string deep = R"({"sleep":1})";
    for (int i = 0; i < 6; ++i) deep = R"({"repeat":{"times":1,"steps":[)" + deep + "]}}";
    CHECK(bad("[" + deep + "]", "nested"));
    CHECK(safe_name("menu_1-a") && !safe_name("") && !safe_name("a/b") && !safe_name("a.b"));
    printf("test_pad_macro: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
