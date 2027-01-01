#include <cstdio>
#include <cstdlib>
#include <string>

#include "../../src/vfs_hook.hpp"

using namespace ps5mod::vfshook;

#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

static std::string hex(const std::vector<uint8_t>& v, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) { s.push_back(d[v[i] >> 4]); s.push_back(d[v[i] & 15]); }
    return s;
}

// The same two listings as host/tests/test_vfs_hook.py (disassembled with objdump and read instruction by instruction).
static const char* kOne = "51415241534989fa4c8d1df1070000418a0a413a0b752084c9740849ffc249ffc3ebecf048ff05dd030000488d3dce080000e900000000"
                          "415b415a59ff25be030000";
static const char* kTwo = "51415241534989fa4c8d1df1070000418a0a413a0b752084c9740849ffc249ffc3ebecf048ff05dd030000488d3dce080000e9320000004989fa"
                          "4c8d1dbf090000418a0a413a0b752084c9740849ffc249ffc3ebecf048ff05ab030000488d3d9c0a0000e900000000415b415a59ff258c030000";

int main() {
    auto one = build_cave({{"/app0/Media/a", "/data/x/a"}});
    CHECK(one.size() == kCaveSize);
    CHECK(hex(one, std::string(kOne).size() / 2) == kOne);
    auto two = build_cave({{"/app0/Media/a", "/data/x/a"}, {"/app0/b", "/data/y"}});
    CHECK(hex(two, std::string(kTwo).size() / 2) == kTwo);
    CHECK(memcmp(&two[kEntryBase], "/app0/Media/a\0", 14) == 0);
    CHECK(memcmp(&two[kEntryBase + kDstDelta], "/data/x/a\0", 10) == 0);
    CHECK(memcmp(&two[kEntryBase + kEntryStride], "/app0/b\0", 8) == 0);
    for (size_t i = 0; i < 16; ++i) CHECK(two[kSlotOff + i] == 0);   // slot and counter start at zero

    arm_wait(two, 0x900000000ULL);                       // the slot points at: pause; jmp [slot]
    uint64_t slot = 0;
    memcpy(&slot, &two[kSlotOff], 8);
    CHECK(slot == 0x900000000ULL + kWaitOff);
    int32_t rel = 0;
    memcpy(&rel, &two[kWaitOff + 4], 4);
    CHECK(two[kWaitOff] == 0xF3 && two[kWaitOff + 1] == 0x90 && two[kWaitOff + 2] == 0xFF && two[kWaitOff + 3] == 0x25);
    CHECK(static_cast<int64_t>(kWaitOff) + 8 + rel == static_cast<int64_t>(kSlotOff));
    CHECK(hex(two, std::string(kTwo).size() / 2) == kTwo);

    // invalid input builds nothing
    CHECK(build_cave({}).empty());
    CHECK(build_cave({{"", "/b"}}).empty());
    CHECK(build_cave({{"/a", ""}}).empty());
    CHECK(build_cave({{"a", "/b"}}).empty());
    CHECK(build_cave({{"/a", "b"}}).empty());
    CHECK(build_cave({{std::string("/") + std::string(255, 'x'), "/b"}}).empty());   // 256 chars
    CHECK(!build_cave({{std::string("/") + std::string(254, 'x'), "/b"}}).empty());  // 255 chars
    CHECK(build_cave({{"/a\x01", "/b"}}).empty());
    CHECK(build_cave({{"/\xc3\xa9", "/b"}}).empty());
    std::vector<Entry> many(kMaxEntries + 1, Entry{"/a", "/b"});
    CHECK(build_cave(many).empty());
    many.pop_back();
    CHECK(!build_cave(many).empty());
    std::string err;
    CHECK(!validate({}, err) && !err.empty());
    std::printf("vfs_hook OK\n");
    return 0;
}
