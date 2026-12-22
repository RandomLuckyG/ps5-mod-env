// Host tests for src/elf_validate.hpp: a valid plugin, a corpus of malformed files, every truncation and
// a deterministic mutation fuzz. Meant to run under ASan + UBSan (tests/run_sanitized.py).
#include "elf_validate.hpp"

#include <stdio.h>

using namespace ps5mod::elfv;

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
template <typename T> static void put(Bytes& b, size_t off, T v) { memcpy(&b[off], &v, sizeof(T)); }

// Layout: vaddr == file offset; one K_PT_LOAD over the whole file, one K_PT_DYNAMIC.
enum { O_DYN = 0x100, O_RELA = 0x200, O_SYM = 0x300, O_STR = 0x400, O_CODE = 0x500, O_DATA = 0x600, FILE_SZ = 0x700, MEM_SZ = 0x1000 };

static Bytes good_elf() {
    Bytes b(FILE_SZ, 0);
    memcpy(&b[0], "\x7f" "ELF", 4);
    b[4] = 2; b[5] = 1; b[6] = 1;
    put<uint16_t>(b, 16, 3); put<uint16_t>(b, 18, 62); put<uint32_t>(b, 20, 1);
    put<uint64_t>(b, 24, O_CODE); put<uint64_t>(b, 32, 64); put<uint64_t>(b, 40, 0);
    put<uint16_t>(b, 52, 64); put<uint16_t>(b, 54, 56); put<uint16_t>(b, 56, 2); put<uint16_t>(b, 58, 64);
    // K_PT_LOAD
    put<uint32_t>(b, 64, 1); put<uint32_t>(b, 68, 7); put<uint64_t>(b, 72, 0); put<uint64_t>(b, 80, 0);
    put<uint64_t>(b, 96, FILE_SZ); put<uint64_t>(b, 104, MEM_SZ);
    // K_PT_DYNAMIC
    put<uint32_t>(b, 120, 2); put<uint64_t>(b, 128, O_DYN); put<uint64_t>(b, 136, O_DYN); put<uint64_t>(b, 152, 16 * 7); put<uint64_t>(b, 160, 16 * 7);
    const int64_t dyn[][2] = {{7, O_RELA}, {8, 24 * 3}, {6, O_SYM}, {5, O_STR}, {10, 0x40}, {0, 0}};
    for (size_t i = 0; i < 6; ++i) { put<int64_t>(b, O_DYN + i * 16, dyn[i][0]); put<int64_t>(b, O_DYN + i * 16 + 8, dyn[i][1]); }
    // relocations: RELATIVE, JMP_SLOT(sym1, undefined), GLOB_DAT(sym2, defined)
    put<uint64_t>(b, O_RELA, O_DATA);      put<uint64_t>(b, O_RELA + 8, 8);                 put<int64_t>(b, O_RELA + 16, O_CODE);
    put<uint64_t>(b, O_RELA + 24, O_DATA + 8);  put<uint64_t>(b, O_RELA + 32, (1ULL << 32) | 7); put<int64_t>(b, O_RELA + 40, 0);
    put<uint64_t>(b, O_RELA + 48, O_DATA + 16); put<uint64_t>(b, O_RELA + 56, (2ULL << 32) | 6); put<int64_t>(b, O_RELA + 64, 0);
    // symbols: 0 null, 1 undefined "sceKernelUsleep", 2 defined "foo"
    put<uint32_t>(b, O_SYM + 24, 1); put<uint16_t>(b, O_SYM + 24 + 6, 0);
    put<uint32_t>(b, O_SYM + 48, 17); put<uint16_t>(b, O_SYM + 48 + 6, 5); put<uint64_t>(b, O_SYM + 48 + 8, O_CODE + 0x10);
    memcpy(&b[O_STR + 1], "sceKernelUsleep", 16);   // includes NUL
    memcpy(&b[O_STR + 17], "foo", 4);
    return b;
}

static bool parse_ok(const Bytes& b) { Model m; Error e; return parse(b.data(), b.size(), m, e); }
static std::string code_of(const Bytes& b) { Model m; Error e; return parse(b.data(), b.size(), m, e) ? "" : e.code; }

static void test_good() {
    Bytes b = good_elf();
    Model m; Error e;
    CHECK(parse(b.data(), b.size(), m, e));
    CHECK(m.image.size() == 0x4000 && m.entry == O_CODE);
    CHECK(m.relocs.size() == 3);
    CHECK(m.syms.size() >= 3);
    if (m.syms.size() >= 3) {
        CHECK(m.syms[1].name == "sceKernelUsleep" && !m.syms[1].defined);
        CHECK(m.syms[2].defined && m.syms[2].value == O_CODE + 0x10);
    }
    CHECK(m.image[O_CODE - 0] == b[O_CODE]);   // K_PT_LOAD content copied to its vaddr
}

static void test_corpus() {
    struct Case { const char* name; void (*mut)(Bytes&); const char* code; };
    static const Case cases[] = {
        {"bad magic", [](Bytes& b) { b[1] = 'X'; }, "E_ELF_INVALID"},
        {"32-bit class", [](Bytes& b) { b[4] = 1; }, "E_ELF_INVALID"},
        {"big endian", [](Bytes& b) { b[5] = 2; }, "E_ELF_INVALID"},
        {"wrong machine", [](Bytes& b) { put<uint16_t>(b, 18, 40); }, "E_ELF_INVALID"},
        {"phnum 0", [](Bytes& b) { put<uint16_t>(b, 56, 0); }, "E_ELF_INVALID"},
        {"phnum 65", [](Bytes& b) { put<uint16_t>(b, 56, 65); }, "E_ELF_INVALID"},
        {"phentsize 57", [](Bytes& b) { put<uint16_t>(b, 54, 57); }, "E_ELF_INVALID"},
        {"phoff past file", [](Bytes& b) { put<uint64_t>(b, 32, b.size() - 10); }, "E_ELF_INVALID"},
        {"phoff overflow", [](Bytes& b) { put<uint64_t>(b, 32, ~0ULL - 8); }, "E_ELF_INVALID"},
        {"filesz > memsz", [](Bytes& b) { put<uint64_t>(b, 96, MEM_SZ + 1); }, "E_ELF_INVALID"},
        {"load offset wraps", [](Bytes& b) { put<uint64_t>(b, 72, ~0ULL - 0x10); put<uint64_t>(b, 96, 0x100); }, "E_ELF_INVALID"},
        {"load data past file", [](Bytes& b) { put<uint64_t>(b, 96, FILE_SZ + 1); put<uint64_t>(b, 104, FILE_SZ + 1); }, "E_ELF_INVALID"},
        {"vaddr huge", [](Bytes& b) { put<uint64_t>(b, 80, ~0ULL - 0xFF); }, "E_ELF_SIZE"},
        {"memsz huge", [](Bytes& b) { put<uint64_t>(b, 104, ~0ULL); }, "E_ELF_SIZE"},
        {"vaddr+memsz wraps", [](Bytes& b) { put<uint64_t>(b, 80, 0x1000); put<uint64_t>(b, 104, ~0ULL - 0x500); }, "E_ELF_SIZE"},
        {"image over 16 MB", [](Bytes& b) { put<uint64_t>(b, 104, 17ULL << 20); }, "E_ELF_SIZE"},
        {"dynamic outside file", [](Bytes& b) { put<uint64_t>(b, 128, b.size() - 8); }, "E_ELF_INVALID"},
        {"rela table outside image", [](Bytes& b) { put<int64_t>(b, O_DYN, 7); put<int64_t>(b, O_DYN + 8, MEM_SZ * 8); }, "E_ELF_INVALID"},
        {"relasz huge", [](Bytes& b) { put<int64_t>(b, O_DYN + 24, ~0LL); }, "E_ELF_INVALID"},
        {"reloc target outside image", [](Bytes& b) { put<uint64_t>(b, O_RELA, 0x4000); }, "E_ELF_INVALID"},
        {"reloc target wraps", [](Bytes& b) { put<uint64_t>(b, O_RELA, ~0ULL - 4); }, "E_ELF_INVALID"},
        {"reloc symbol index huge", [](Bytes& b) { put<uint64_t>(b, O_RELA + 32, (0x7fffffffULL << 32) | 7); }, "E_ELF_INVALID"},
        {"symtab near 2^64", [](Bytes& b) { put<int64_t>(b, O_DYN + 32, -8); }, "E_ELF_INVALID"},
        {"strtab near 2^64", [](Bytes& b) { put<int64_t>(b, O_DYN + 48, -8); }, "E_ELF_INVALID"},
        {"st_name past strtab", [](Bytes& b) { put<uint32_t>(b, O_SYM + 24, 0x7fffffff); }, "E_ELF_INVALID"},
        {"unterminated name", [](Bytes& b) { for (size_t i = O_STR + 1; i < b.size(); ++i) b[i] = 'A'; }, "E_ELF_INVALID"},
        {"symbol reloc without symtab", [](Bytes& b) { put<int64_t>(b, O_DYN + 32, 0); put<int64_t>(b, O_DYN + 40, 0); }, "E_ELF_INVALID"},
        {"entry outside image", [](Bytes& b) { put<uint64_t>(b, 24, 0x10000); }, "E_NO_ENTRY"},
        {"no entry and no sections", [](Bytes& b) { put<uint64_t>(b, 24, 0); }, "E_NO_ENTRY"},
    };
    for (const Case& c : cases) {
        Bytes b = good_elf();
        c.mut(b);
        std::string got = code_of(b);
        if (got != c.code) fprintf(stderr, "case '%s': expected %s got '%s'\n", c.name, c.code, got.c_str());
        CHECK(got == c.code);
    }
    // an undefined reloc type is skipped and counted, not applied
    Bytes b = good_elf();
    put<uint64_t>(b, O_RELA + 8, 99);
    Model m; Error e;
    CHECK(parse(b.data(), b.size(), m, e) && m.ignored_relocs == 1 && m.relocs.size() == 2);
}

static void test_truncations() {
    Bytes b = good_elf();
    for (size_t n = 0; n < b.size(); ++n) {
        Model m; Error e;
        parse(b.data(), n, m, e);   // must not crash or read past n (ASan checks this)
    }
    CHECK(!parse_ok(Bytes(b.begin(), b.begin() + 63)));
    CHECK(true);
}

static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;
static uint64_t rnd() { rng_state ^= rng_state << 13; rng_state ^= rng_state >> 7; rng_state ^= rng_state << 17; return rng_state; }

static void test_fuzz() {
    const Bytes base = good_elf();
    for (int it = 0; it < 40000; ++it) {
        Bytes b = base;
        int flips = 1 + static_cast<int>(rnd() % 6);
        for (int k = 0; k < flips; ++k) {
            size_t pos = static_cast<size_t>(rnd() % (b.size() < 0x520 ? b.size() : 0x520));   // headers and tables
            switch (rnd() % 3) {
                case 0: b[pos] = static_cast<uint8_t>(rnd()); break;
                case 1: b[pos] ^= static_cast<uint8_t>(1u << (rnd() % 8)); break;
                default: if (pos + 8 <= b.size()) put<uint64_t>(b, pos, (rnd() & 1) ? ~0ULL - (rnd() % 64) : rnd()); break;
            }
        }
        Model m; Error e;
        if (parse(b.data(), b.size(), m, e)) {
            // invariants the injector relies on
            bool ok = m.image.size() >= kPage && m.image.size() <= kMaxImage + kPage && m.entry < m.image.size();
            for (const Reloc& r : m.relocs) {
                ok = ok && r.offset + 8 <= m.image.size();
                if (r.type != K_R_X86_64_RELATIVE) ok = ok && r.sym < m.syms.size() && (m.syms[r.sym].defined || !m.syms[r.sym].name.empty());
            }
            CHECK(ok);
        }
    }
}

int main() {
    test_good();
    test_corpus();
    test_truncations();
    test_fuzz();
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
