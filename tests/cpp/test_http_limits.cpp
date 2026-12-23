#include <cstdio>
#include <cstdlib>
#include <string>
#include "http_limits.hpp"
using namespace ps5mod::httplimits;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
int main() {
    const size_t np = std::string::npos;
    CHECK(header_state(np, 100, 10) == HeaderState::NeedMore);
    CHECK(header_state(120, 400, 10) == HeaderState::Ready);
    CHECK(header_state(kMaxHeaderBytes, kMaxHeaderBytes + 10, 10) == HeaderState::Ready);       // exactly at the limit
    CHECK(header_state(kMaxHeaderBytes + 1, kMaxHeaderBytes + 10, 10) == HeaderState::TooLarge);  // end found, but too far
    CHECK(header_state(np, kMaxHeaderBytes, 10) == HeaderState::NeedMore);
    CHECK(header_state(np, kMaxHeaderBytes + 1, 10) == HeaderState::TooLarge);                  // endless headers: stop at 16 KB
    CHECK(header_state(np, 10, kHeaderDeadlineMs) == HeaderState::NeedMore);
    CHECK(header_state(np, 10, kHeaderDeadlineMs + 1) == HeaderState::TooSlow);                 // slow drip
    CHECK(header_state(np, kMaxHeaderBytes + 1, kHeaderDeadlineMs + 1) == HeaderState::TooLarge);
    CHECK(header_state(300, 400, kHeaderDeadlineMs + 5000) == HeaderState::Ready);              // late but complete is fine
    std::printf("http_limits OK\n");
    return 0;
}
