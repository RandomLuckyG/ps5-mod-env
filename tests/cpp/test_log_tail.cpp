// Unit tests for src/log_tail.hpp (following a growing, truncated or rewritten file).
#include "log_tail.hpp"
#include <stdio.h>
static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
using namespace ps5mod;
using V = std::vector<std::string>;

// A file in memory, read the way file_follow.hpp reads a real one.
struct Fake {
    bool exists = true;
    std::string data;
    uint64_t inode = 7;
    FileState st() const { FileState s; s.exists = exists; s.size = exists ? data.size() : 0; s.inode = exists ? inode : 0; return s; }
};
static V poll(LogTail& t, const Fake& f) {
    V out;
    for (int i = 0; i < 2; ++i) {
        const auto p = t.plan(f.st());
        if (!p.len) break;
        const std::string d = f.data.substr(p.offset, p.len);
        if (t.absorb(p, d.data(), d.size(), out)) break;
    }
    return out;
}

int main() {
    {   // only lines written after begin()
        Fake f; f.data = "old one\nold two\n";
        LogTail t; t.begin(f.st());
        CHECK(poll(t, f).empty());
        f.data += "new\r\nsecond\n";
        CHECK((poll(t, f) == V{"new", "second"}));
        CHECK(t.offset() == f.data.size());
        CHECK(poll(t, f).empty());
    }
    {   // a line that arrives in two pieces is reported once, complete
        Fake f; LogTail t; t.begin(f.st());
        f.data = "client st";
        CHECK(poll(t, f).empty());
        f.data += "ate 13\n";
        CHECK((poll(t, f) == V{"client state 13"}));
    }
    {   // a last line without a line end is reported when it stops growing, once
        Fake f; LogTail t; t.begin(f.st());
        f.data = "done";
        CHECK(poll(t, f).empty());
        CHECK((poll(t, f) == V{"done"}));
        CHECK(poll(t, f).empty());
    }
    {   // missing at first, then created
        Fake f; f.exists = false;
        LogTail t; t.begin(f.st());
        CHECK(poll(t, f).empty());
        f.exists = true; f.data = "first\n";
        CHECK((poll(t, f) == V{"first"}));
    }
    {   // truncated and shorter
        Fake f; f.data = "a long old log line\n";
        LogTail t; t.begin(f.st());
        f.data = "boot\n";
        CHECK((poll(t, f) == V{"boot"}));
    }
    {   // deleted and created again, already longer than before
        Fake f; f.data = "aaa\n";
        LogTail t; t.begin(f.st());
        f.inode = 8; f.data = "aaa\nbbb\n";
        CHECK((poll(t, f) == V{"aaa", "bbb"}));
    }
    {   // rewritten in place (same file number), already longer: the anchor shows it
        Fake f; LogTail t; t.begin(f.st());
        f.data = "run 1 start\n";
        poll(t, f);
        f.data = "run 2 start\nrun 2 more\n";
        CHECK((poll(t, f) == V{"run 2 start", "run 2 more"}));
    }
    {   // the same with an anchor given at the start
        Fake f; f.data = "run 1\n";
        LogTail t; t.begin(f.st()); t.set_anchor("run 1\n");
        f.data = "run 2\nmore\n";
        CHECK((poll(t, f) == V{"run 2", "more"}));
    }
    {   // an unknown file number never counts as a new file
        Fake f; f.inode = 0; f.data = "x\n";
        LogTail t; t.begin(f.st());
        f.data += "y\n"; f.inode = 0;
        CHECK((poll(t, f) == V{"y"}));
    }
    {   // continue from an earlier answer; a position past the end means the file was truncated
        Fake f; f.data = "one\ntwo\nthree\n";
        LogTail t; t.begin_at(f.st(), 4);
        CHECK((poll(t, f) == V{"two", "three"}));
        LogTail u; u.begin_at(f.st(), 9999);
        CHECK(poll(u, f).size() == 3);
    }
    {   // very long line and a big backlog
        Fake f; LogTail t; t.begin(f.st());
        f.data = std::string(LogTail::kMaxLine + 10, 'x') + "\n";
        const V v = poll(t, f);
        CHECK(v.size() == 2 && v[0].size() == LogTail::kMaxLine && v[1].size() == 10);
        for (int i = 0; i < 60000; ++i) f.data += "0123456789\n";
        size_t n = 0;
        for (int i = 0; i < 10; ++i) n += poll(t, f).size();
        CHECK(n == 60000);
    }
    CHECK(tail_start("a\nb\nc\n", 2) == 2);
    CHECK(tail_start("a\nb\nc", 1) == 4);
    CHECK(tail_start("a\nb\n", 9) == 0);
    CHECK(tail_start("", 3) == 0);
    CHECK(tail_start("\n\n", 1) == 1);
    uint64_t v = 0;
    CHECK(parse_dec("120", v) && v == 120);
    CHECK(!parse_dec("", v) && !parse_dec("-1", v) && !parse_dec("0x10", v) && !parse_dec("9999999999999999999", v));
    CHECK(pattern_ok("client state [0-9]+") && pattern_ok("a{2,3}"));
    CHECK(!pattern_ok("") && !pattern_ok("((a{1,255}){1,255}){1,255}") && !pattern_ok(std::string(300, 'a')));
    printf("test_log_tail: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
