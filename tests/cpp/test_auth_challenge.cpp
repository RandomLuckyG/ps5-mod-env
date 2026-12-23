#include <stdio.h>

#include "auth_challenge.hpp"

using namespace ps5mod;

static int g_fail = 0, g_n = 0;
#define CHECK(c) do { ++g_n; if (!(c)) { ++g_fail; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::string sha(const std::string& s) {
    Sha256 h; h.update(s.data(), s.size());
    unsigned char o[32]; h.final(o);
    return to_hex_lower(o, 32);
}
static std::string hm(const std::string& k, const std::string& m) {
    unsigned char o[32]; hmac_sha256(k, m, o);
    return to_hex_lower(o, 32);
}

int main() {
    CHECK(sha("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // chunked == one shot, across the 64-byte block boundary
    Sha256 c; std::string big(1000, 'x');
    for (size_t i = 0; i < big.size(); i += 7) c.update(big.data() + i, std::min<size_t>(7, big.size() - i));
    unsigned char o[32]; c.final(o);
    CHECK(to_hex_lower(o, 32) == sha(big));
    // RFC 4231 test cases 1, 2 and 6 (key longer than the block size)
    CHECK(hm(std::string(20, '\x0b'), "Hi There") == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    CHECK(hm("Jefe", "what do ya want for nothing?") == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    CHECK(hm(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First") ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");

    // MAC binds PIN, nonce, method and path
    std::string n = "00112233445566778899aabbccddeeff";
    std::string m = challenge_mac("123456", n, "GET", "/health");
    CHECK(m.size() == 64);
    CHECK(m == "6ee86f61e87c87f780f553477f6546a63d6e450039266ffeaf3e3f8e6ed4fae5");   // same value the Python client computes
    CHECK(m == challenge_mac("123456", n, "GET", "/health"));
    CHECK(m != challenge_mac("123457", n, "GET", "/health"));
    CHECK(m != challenge_mac("123456", n, "POST", "/health"));
    CHECK(m != challenge_mac("123456", n, "GET", "/healtx"));
    CHECK(m != challenge_mac("123456", "00112233445566778899aabbccddee00", "GET", "/health"));

    // nonce store: single use, expiry, bounded
    ChallengeStore st;
    CHECK(st.add("aaaaaaaaaaaaaaaa", 100));
    CHECK(st.consume("aaaaaaaaaaaaaaaa", 110));
    CHECK(!st.consume("aaaaaaaaaaaaaaaa", 111));        // replay
    CHECK(st.add("bbbbbbbbbbbbbbbb", 100));
    CHECK(!st.consume("bbbbbbbbbbbbbbbb", 130));        // expired (30 s)
    CHECK(!st.consume("cccccccccccccccc", 100));        // never issued
    ChallengeStore full;
    for (size_t i = 0; i < ChallengeStore::kMaxOutstanding; ++i) CHECK(full.add("n" + std::to_string(i), 0));
    CHECK(!full.add("overflow", 1));
    CHECK(full.add("later", 31));                       // old ones expired, room again
    CHECK(full.size() == 1);

    std::string pn, pm;
    CHECK(parse_auth_response(n + ":" + m, pn, pm) && pn == n && pm == m);
    CHECK(!parse_auth_response("nocolon", pn, pm));
    CHECK(!parse_auth_response(n + ":short", pn, pm));
    CHECK(!parse_auth_response("ZZ" + n + ":" + m, pn, pm));
    CHECK(!parse_auth_response(n + ":" + std::string(64, 'G'), pn, pm));
    CHECK(const_time_equal("abc", "abc") && !const_time_equal("abc", "abd") && !const_time_equal("abc", "ab"));

    // optional strong secret
    CHECK(!is_auth_secret(""));
    CHECK(!is_auth_secret("123456"));
    CHECK(!is_auth_secret(std::string(31, 'a')));
    CHECK(is_auth_secret(std::string(32, 'a')));
    CHECK(is_auth_secret(std::string(128, 'F')));
    CHECK(!is_auth_secret(std::string(129, 'a')));
    CHECK(!is_auth_secret(std::string(31, 'a') + "g"));
    const std::string sec(32, 'b');
    CHECK(pick_challenge_key(sec, "123456") == sec);
    CHECK(pick_challenge_key("", "123456") == "123456");
    CHECK(pick_challenge_key("short", "123456") == "123456");
    CHECK(challenge_mac(sec, n, "GET", "/health") != challenge_mac("123456", n, "GET", "/health"));

    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
