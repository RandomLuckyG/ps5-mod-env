// Host-side unit tests for the platform-independent helpers in src/common.hpp
// (hex, base64, JSON escape/parse, response envelopes). No PS5 SDK needed:
//   g++ -std=c++17 -Isrc tests/cpp/test_common.cpp -o build/test_common && build/test_common
#include "common.hpp"

#include <stdio.h>

// Stub for the PS5 libkernel symbol referenced by notify_toast().
extern "C" int sceKernelSendNotificationRequest(int, ps5_notify_request*, size_t, int) { return 0; }

using namespace ps5mod;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_fails++;                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                        \
    } while (0)

static void test_hex() {
    const uint8_t d[] = {0x00, 0x0f, 0xa5, 0xff};
    CHECK(hex_encode(d, 4) == "000fa5ff");
    CHECK(hex_encode(d, 0).empty());
    std::vector<uint8_t> out;
    CHECK(hex_decode("000fA5ff", out));
    CHECK(out.size() == 4 && out[2] == 0xa5 && out[3] == 0xff);
    CHECK(!hex_decode("abc", out));   // odd length
    CHECK(!hex_decode("zz", out));    // bad digit
    CHECK(hex_u64(0x1234abcdULL).find("1234abcd") != std::string::npos);
    CHECK(hex_nibble('g') < 0);
    CHECK(hex_nibble('F') == 15);
}

static void test_base64() {
    const char* cases[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    const char* want[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    for (int i = 0; i < 7; i++) {
        std::string s = cases[i];
        std::string enc = base64_encode(reinterpret_cast<const uint8_t*>(s.data()), s.size());
        CHECK(enc == want[i]);
        std::vector<uint8_t> dec;
        CHECK(base64_decode(enc, dec));
        CHECK(std::string(dec.begin(), dec.end()) == s);
    }
    std::vector<uint8_t> bin(256);
    for (int i = 0; i < 256; i++) bin[i] = static_cast<uint8_t>(i);
    std::vector<uint8_t> back;
    CHECK(base64_decode(base64_encode(bin.data(), bin.size()), back) && back == bin);
    std::vector<uint8_t> junk;
    CHECK(!base64_decode("!!!!", junk));
}

static void test_fnv() {
    // Known FNV-1a 64 vectors.
    CHECK(fnv1a_64(reinterpret_cast<const uint8_t*>(""), 0) == 0xcbf29ce484222325ULL);
    CHECK(fnv1a_64(reinterpret_cast<const uint8_t*>("a"), 1) == 0xaf63dc4c8601ec8cULL);
    CHECK(fnv1a_64(reinterpret_cast<const uint8_t*>("foobar"), 6) == 0x85944171f73967e8ULL);
}

static void test_json_escape() {
    CHECK(json_escape("plain") == "plain");
    CHECK(json_escape("a\"b\\c") == "a\\\"b\\\\c");
    CHECK(json_escape("l1\nl2\t") == "l1\\nl2\\t");
    CHECK(json_escape(std::string(1, '\x01')) == "\\u0001");
    CHECK(json_escape("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z") == "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z");
    CHECK(json_escape("a\xFFz") == "a\\ufffdz");
    CHECK(json_escape("cut \xE2\x82") == "cut \\ufffd\\ufffd");
    CHECK(json_escape("\xC0\xAF\xED\xA0\x80") == "\\ufffd\\ufffd\\ufffd\\ufffd\\ufffd");   // overlong, half of a pair
    CHECK(json_float(1.5) == "1.5" && json_float(0.001) == "0.001");
    CHECK(json_float(strtod("nan", nullptr)) == "null" && json_float(-strtod("inf", nullptr)) == "null");
    CHECK(json_str("x") == "\"x\"");
    // Escaped output must parse back to the original.
    const std::string nasty = "q\"\\\n\r\t\x1f end";
    JsonVal v;
    CHECK(parse_json(json_str(nasty), v) && v.type == JsonVal::String && v.sval == nasty);
}

static void test_json_parse() {
    JsonVal v;
    CHECK(parse_json("{\"a\":1,\"b\":\"x\",\"c\":true,\"d\":[1,2,3],\"e\":null,\"f\":-2.5}", v));
    CHECK(v.type == JsonVal::Object);
    CHECK(v.i64("a") == 1);
    CHECK(v.str("b") == "x");
    CHECK(v.boolean("c"));
    CHECK(v.has("e") && v.get("e")->type == JsonVal::Null);
    CHECK(v.f64("f") == -2.5);
    CHECK(v.get("d") && v.get("d")->aval.size() == 3);
    CHECK(v.i64("missing", 42) == 42);
    CHECK(v.str("a", "def") == "def");  // wrong type falls back to default

    // Numbers given as strings (hex addresses are common in the API).
    CHECK(parse_json("{\"addr\":\"0x1000\",\"n\":\"12\"}", v));
    CHECK(v.u64("addr") == 0x1000);
    CHECK(v.i64("n") == 12);

    // A value sent as a JSON number reads the same as the text form (POST /scan/value searched for 0 before).
    CHECK(parse_json("{\"i\":123456,\"neg\":-7,\"f\":1.5,\"s\":\"99\",\"b\":true}", v));
    CHECK(v.text("i", "0") == "123456" && v.text("neg", "0") == "-7");
    CHECK(strtod(v.text("f", "0").c_str(), nullptr) == 1.5);
    CHECK(v.text("s", "0") == "99" && v.text("missing", "0") == "0" && v.text("b", "0") == "0");

    // 64-bit addresses must survive.
    CHECK(parse_json("{\"p\":\"0xfffffffffffffff0\"}", v));
    CHECK(v.u64("p") == 0xfffffffffffffff0ULL);

    CHECK(parse_json("  [ ]  ", v) && v.type == JsonVal::Array && v.aval.empty());
    CHECK(parse_json("\"\\u00e9\"", v) && v.type == JsonVal::String && v.sval == "\xC3\xA9");
    CHECK(parse_json("\"\\u20ac\\ud83d\\ude00\"", v) && v.sval == "\xE2\x82\xAC\xF0\x9F\x98\x80");
    CHECK(parse_json("\"\\ud83dx\\ude00\"", v) && v.sval == "\xEF\xBF\xBDx\xEF\xBF\xBD");
    CHECK(parse_json("\"\\ud83d\\u0041\"", v) && v.sval == "\xEF\xBF\xBD" "A");
    CHECK(!parse_json("\"\\ud83d\\u00", v));
    CHECK(parse_json("[31, \"0x1F\", \"-1\", true, \"0x1Fz\", \"\", null]", v) && v.aval.size() == 7);
    uint64_t n = 0;
    CHECK(v.aval[0].as_u64(n) && n == 31);
    CHECK(v.aval[1].as_u64(n) && n == 31);
    CHECK(v.aval[2].as_u64(n) && n == ~0ULL);
    CHECK(v.aval[3].as_u64(n) && n == 1);
    CHECK(!v.aval[4].as_u64(n) && !v.aval[5].as_u64(n) && !v.aval[6].as_u64(n));
}

static void test_json_reject_malformed() {
    JsonVal v;
    const char* bad[] = {"", "{", "{\"a\":}", "{\"a\" 1}", "[1,2", "tru", "{\"a\":1,}x",
                         "\"unterminated", "{'a':1}", "nul"};
    for (const char* s : bad) CHECK(!parse_json(s, v));
}

static void test_json_depth_bomb() {
    // A hostile request body must not blow the stack of the daemon.
    std::string deep(100000, '[');
    JsonVal v;
    CHECK(!parse_json(deep, v));
    std::string deepobj;
    for (int i = 0; i < 100000; i++) deepobj += "{\"a\":";
    CHECK(!parse_json(deepobj, v));
}

static void test_json_error_position() {
    JsonVal v;
    size_t pos = 999;
    CHECK(!parse_json_pos("{\"a\": }", v, &pos));
    CHECK(pos >= 5 && pos <= 8);
    CHECK(parse_json_pos("{\"a\":1}", v, &pos));
    CHECK(!parse_json_pos("garbage", v, &pos) && pos == 0);
    CHECK(!parse_json_pos("{\"a\":1} trailing", v, nullptr));  // nullptr is allowed
    CHECK(!parse_json_pos("{\"a\":1}x", v, &pos) && pos >= 7);
}

static void test_append_field() {
    std::string o = ok_resp("{\"x\":1}");
    CHECK(json_append_field(o, "backup_warning", json_str("disk \"full\"")));
    JsonVal v;
    CHECK(parse_json(o, v) && v.boolean("ok") && v.str("backup_warning") == "disk \"full\"");
    CHECK(v.get("data") && v.get("data")->i64("x") == 1);   // existing members untouched
    std::string e = "{}";
    CHECK(json_append_field(e, "a", "1") && e == "{\"a\":1}");
    std::string notobj = "[1]";
    CHECK(!json_append_field(notobj, "a", "1") && notobj == "[1]");
    std::string empty;
    CHECK(!json_append_field(empty, "a", "1"));
}

static void test_response_envelope() {
    JsonVal v;
    CHECK(parse_json(ok_resp("{\"x\":1}", "hi"), v));
    CHECK(v.boolean("ok") && v.get("data") && v.get("data")->i64("x") == 1);
    CHECK(parse_json(err_resp("E_TEST", "bad \"thing\""), v));
    CHECK(!v.boolean("ok") && v.str("code") == "E_TEST");
}

static void* thread_body(void* arg) { *static_cast<int*>(arg) = 42; return nullptr; }

static void test_create_thread() {
    int v = 0;
    pthread_t t;
    CHECK(ps5mod::create_thread(&t, thread_body, &v, ps5mod::kBackgroundStackBytes) == 0);
    pthread_join(t, nullptr);
    CHECK(v == 42);
    CHECK(ps5mod::kClientStackBytes >= ps5mod::kBackgroundStackBytes && ps5mod::kBackgroundStackBytes >= 256 * 1024);
    // Console finding: 1 MB request threads broke the daemon after the second big scan; 4 MB is the tested value.
    CHECK(ps5mod::kClientStackBytes >= 4 * 1024 * 1024);
}

int main() {
    test_create_thread();
    test_hex();
    test_base64();
    test_fnv();
    test_json_escape();
    test_json_parse();
    test_json_reject_malformed();
    test_json_depth_bomb();
    test_json_error_position();
    test_append_field();
    test_response_envelope();
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
