#include <cstdio>
#include <cstdlib>
#include "local_token.hpp"
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
int main() {
    const unsigned char a[4] = {0x00, 0xAB, 0x0F, 0xFF}, b[4] = {0x00, 0xAB, 0x0F, 0xFE};
    CHECK(ps5mod::hex_token(a, 4) == "00ab0fff");
    CHECK(ps5mod::hex_token(a, 4) != ps5mod::hex_token(b, 4));
    CHECK(ps5mod::hex_token(a, 0).empty());
    unsigned char sixteen[16] = {0};
    CHECK(ps5mod::hex_token(sixteen, 16).size() == 32);
    std::printf("local_token OK\n");
    return 0;
}
