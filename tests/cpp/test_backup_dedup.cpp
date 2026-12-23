#include <stdio.h>

#include "backup_dedup.hpp"

using namespace ps5mod;

static int g_fail = 0, g_n = 0;
#define CHECK(c) do { ++g_n; if (!(c)) { ++g_fail; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static FileSig sig(const char* s) {
    Fnv1a64 h;
    size_t n = 0;
    while (s[n]) ++n;
    h.update(s, n);
    return FileSig{n, h.value()};
}

int main() {
    // hash: known FNV-1a vectors, chunking does not matter
    Fnv1a64 e;
    CHECK(e.value() == 14695981039346656037ULL);
    Fnv1a64 a; a.update("a", 1);
    CHECK(a.value() == 0xaf63dc4c8601ec8cULL);
    Fnv1a64 x, y;
    x.update("hello world", 11);
    y.update("hello ", 6); y.update("world", 5);
    CHECK(x.value() == y.value());

    TreeSig t1{{"1/a.bin", sig("abc")}, {"1/b.bin", sig("xyz")}};
    TreeSig t2 = t1;
    CHECK(trees_identical(t1, t2));
    t2["1/b.bin"] = sig("xyZ");                     // same size, different content
    CHECK(!trees_identical(t1, t2));
    TreeSig t3 = t1; t3["1/c.bin"] = sig("q");      // extra file
    CHECK(!trees_identical(t1, t3));
    TreeSig t4 = t1; t4.erase("1/a.bin");           // missing file
    CHECK(!trees_identical(t1, t4));
    TreeSig t5{{"1/a.bin", sig("abc")}, {"2/b.bin", sig("xyz")}};   // same content, other path
    CHECK(!trees_identical(t1, t5));
    CHECK(!trees_identical(TreeSig{}, TreeSig{}));  // two empty backups are never "the same save"

    std::vector<std::string> names{"1700000000100", "1700000000300", "junk", "1700000000200", "1700000000500"};
    CHECK(newest_before(names, "1700000000400") == "1700000000300");
    CHECK(newest_before(names, "1700000000100") == "");
    CHECK(newest_before(names, "1700000000600") == "1700000000500");
    CHECK(newest_before(names, "notanumber") == "");
    CHECK(newest_before({}, "1700000000400") == "");
    CHECK(newest_before({"9", "10"}, "11") == "10");   // numeric, not lexical

    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
