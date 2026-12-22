// Host tests for src/patch_parse.hpp (AOB + XML patch parsing), including hostile input.
#include "patch_parse.hpp"

#include <stdio.h>

using namespace ps5mod;
using namespace ps5mod::patchp;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

typedef std::vector<uint8_t> Bytes;

static void test_aob() {
    Bytes pat, mask;
    CHECK(parse_aob_string("48 8B ?? 05 * FF", pat, mask));
    CHECK(pat.size() == 6 && mask == Bytes({1, 1, 0, 1, 0, 1}) && pat[0] == 0x48 && pat[5] == 0xFF);
    CHECK(parse_aob_string("  de   AD  ", pat, mask) && pat == Bytes({0xDE, 0xAD}));
    CHECK(!parse_aob_string("", pat, mask));
    CHECK(!parse_aob_string("   ", pat, mask));
    CHECK(!parse_aob_string("4", pat, mask));
    CHECK(!parse_aob_string("123", pat, mask));
    CHECK(!parse_aob_string("ZZ", pat, mask));
    CHECK(!parse_aob_string("48 8B 0x05", pat, mask));
    // matching
    parse_aob_string("48 ?? C3", pat, mask);
    const uint8_t mem[] = {0x00, 0x48, 0x99, 0xC3, 0x48, 0x00, 0xC4, 0x48, 0x01, 0xC3};
    CHECK(aob_match_at(mem, 1, pat, mask));
    CHECK(!aob_match_at(mem, 4, pat, mask));
    CHECK(aob_match_at(mem, 7, pat, mask));
    int hits = 0;
    for (size_t i = 0; i + pat.size() <= sizeof(mem); ++i) hits += aob_match_at(mem, i, pat, mask);
    CHECK(hits == 2);
}

static void test_scalars() {
    uint64_t v = 0;
    CHECK(xml_number("0x10", false, v) && v == 16);
    CHECK(xml_number("$ff", false, v) && v == 255);
    CHECK(xml_number("#1F", false, v) && v == 31);
    CHECK(xml_number(" 42 ", false, v) && v == 42);
    CHECK(xml_number("-1", true, v) && v == ~0ULL);
    CHECK(!xml_number("-1", false, v) || v == ~0ULL);   // strtoull wraps negatives; must not crash
    CHECK(!xml_number("", false, v) && !xml_number("$", false, v) && !xml_number("12z", false, v));
    CHECK(!xml_number("99999999999999999999999", false, v));   // ERANGE
    CHECK(xml_unescape("a &amp; b &lt;c&gt; &quot;q&quot; &apos;s&apos; &bogus;") == "a & b <c> \"q\" 's' &bogus;");
    CHECK(xml_unescape("&amp") == "&amp");
    CHECK(xml_unescape_text("a\\nb\\x41\\\\") == "a\nbA\\");
    CHECK(xml_unescape_text("end\\") == "end\\");
    CHECK(xml_unescape_text("\\x4") == "x4");
    CHECK(app_ver_equal("01.000.021", "01.00.021") && !app_ver_equal("01.00", "01.01") && app_ver_equal("01.00", "01.000"));
    CHECK(app_ver_list_matches("01.00,01.01", "01.01") && app_ver_list_matches("mask", "99.99") && app_ver_list_matches("", "1"));
    CHECK(!app_ver_list_matches("01.00;01.02", "01.01"));
    CHECK(xml_is_ps_title("PPSA01234") && xml_is_ps_title("CUSA00001") && !xml_is_ps_title("ABC") && !xml_is_ps_title(""));
    CHECK(xml_elf_is_eboot("") && xml_elf_is_eboot("EBOOT.BIN") && !xml_elf_is_eboot("libc.prx"));
}

static void test_lines() {
    Bytes o;
    CHECK(xml_line_bytes("byte", "0x90", o) && o == Bytes({0x90}));
    CHECK(xml_line_bytes("bytes16", "0x1234", o) && o == Bytes({0x34, 0x12}));
    CHECK(xml_line_bytes("bytes32", "$deadbeef", o) && o == Bytes({0xEF, 0xBE, 0xAD, 0xDE}));
    CHECK(xml_line_bytes("bytes64", "1", o) && o.size() == 8 && o[0] == 1);
    CHECK(xml_line_bytes("bytes", "90 90, C3", o) && o == Bytes({0x90, 0x90, 0xC3}));
    CHECK(xml_line_bytes("bytes", "0x9090", o) && o == Bytes({0x90, 0x90}));
    CHECK(!xml_line_bytes("bytes", "9", o) && !xml_line_bytes("bytes", "", o) && !xml_line_bytes("bytes", "GG", o));
    CHECK(xml_line_bytes("float32", "1.0", o) && o == Bytes({0, 0, 0x80, 0x3F}));
    CHECK(xml_line_bytes("float64", "1.0", o) && o.size() == 8 && o[7] == 0x3F);
    CHECK(xml_line_bytes("utf8", "hi", o) && o == Bytes({'h', 'i'}));
    CHECK(xml_line_bytes("UTF16", "hi", o) && o == Bytes({'h', 0, 'i', 0}));
    CHECK(!xml_line_bytes("utf8", "", o));
    CHECK(!xml_line_bytes("nonsense", "1", o));
    CHECK(!xml_line_bytes("byte", "xyz", o));
}

static const char* kXml =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Patch>\n"
    "  <TitleID><ID>PPSA01234</ID></TitleID>\n"
    "  <Metadata Title=\"Game &amp; Co\" Name=\"60 FPS\" Note=\"fast &quot;mode&quot;\" Author=\"me\" PatchVer=\"1.0\" "
    "AppVer=\"01.002.001\" AppElf=\"eboot.bin\" ImageBase=\"0x400000\" isEnabled=\"false\">\n"
    "    <PatchList>\n"
    "      <Line Type=\"bytes\" Address=\"0x045ec831\" Value=\"9090909090909090\"/>\n"
    "      <Line Type=\"float32\" Address=\"0x1000\" Value=\"60.0\"/>\n"
    "    </PatchList>\n  </Metadata>\n"
    "  <Metadata Name=\"No blur\" AppVer=\"01.00\" ImageBase=\"$500000\"><PatchList>"
    "<Line Type=\"byte\" Address=\"0x10\" Value=\"0\"/></PatchList></Metadata>\n</Patch>\n";

static void test_blocks() {
    std::vector<XmlBlock> b;
    xml_split_blocks(kXml, "/data/x/PPSA01234.xml", b);
    CHECK(b.size() == 2);
    if (b.size() == 2) {
        CHECK(b[0].name == "60 FPS" && b[0].title == "Game & Co" && b[0].note == "fast \"mode\"" && b[0].author == "me");
        CHECK(b[0].app_ver == "01.002.001" && b[0].app_elf == "eboot.bin" && b[0].enabled_attr == "false");
        CHECK(b[0].image_base == 0x400000 && b[0].lines == 2 && b[0].file == "/data/x/PPSA01234.xml");
        CHECK(b[1].name == "No blur" && b[1].image_base == 0x500000 && b[1].lines == 1);
    }
    // legacy bare file
    std::vector<XmlBlock> l;
    xml_split_blocks("<Patches><PatchLine Rva=\"0x10\" Value=\"90\"/><PatchLine Rva=\"0x20\" Value=\"91\"/></Patches>", "/d/old.xml", l);
    CHECK(l.size() == 1 && l[0].name == "old.xml" && l[0].lines == 2 && l[0].enabled_attr == "true");
    // nothing useful
    std::vector<XmlBlock> n;
    xml_split_blocks("", "/d/e.xml", n);
    xml_split_blocks("<html></html>", "/d/e.xml", n);
    CHECK(n.empty());
    // unterminated blocks must not loop or crash
    std::vector<XmlBlock> u;
    xml_split_blocks("<Metadata Name=\"x\"", "/d/u.xml", u);
    xml_split_blocks("<Metadata Name=\"x\">no end", "/d/u.xml", u);
    CHECK(u.empty());
    // attribute lookup must not match a suffix of another attribute name
    CHECK(xml_attr("<Metadata XName=\"bad\" Name=\"good\">", "Name") == "good");
    CHECK(xml_attr("<Metadata Name=\"unterminated", "Name").empty());
}

static uint64_t st = 0x2545F4914F6CDD1DULL;
static uint64_t rnd() { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return st; }

static void test_hostile() {
    const std::string base = kXml;
    for (size_t n = 0; n <= base.size(); ++n) {          // every truncation
        std::vector<XmlBlock> b;
        xml_split_blocks(base.substr(0, n), "/d/t.xml", b);
    }
    for (int it = 0; it < 20000; ++it) {                  // random byte mutations
        std::string m = base;
        for (int k = 0; k < 4; ++k) m[rnd() % m.size()] = static_cast<char>(rnd());
        std::vector<XmlBlock> b;
        xml_split_blocks(m, "/d/m.xml", b);
        Bytes o;
        for (const XmlBlock& blk : b) xml_line_bytes("bytes", blk.name, o);
    }
    for (int it = 0; it < 5000; ++it) {                   // random AOB / number / line strings
        std::string s;
        size_t len = rnd() % 24;
        for (size_t k = 0; k < len; ++k) s.push_back("0123456789abcdefxX?$#-, \\\"&;"[rnd() % 28]);
        Bytes p, mk, o;
        uint64_t v;
        parse_aob_string(s, p, mk);
        xml_number(s, true, v);
        xml_unescape_text(s);
        xml_unescape(s);
        xml_line_bytes("bytes", s, o);
        xml_line_bytes("utf16", s, o);
        app_ver_list_matches(s, s);
    }
    CHECK(true);
}

int main() {
    test_aob();
    test_scalars();
    test_lines();
    test_blocks();
    test_hostile();
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
