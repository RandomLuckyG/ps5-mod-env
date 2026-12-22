#pragma once

// Defensive ELF64 loader model for plugin injection. Everything read from the (untrusted) file is checked
// before it is used: header, program headers, K_PT_LOAD ranges, dynamic table, relocation tables, symbol and
// string indexes, section headers. The result is a plain model (image + relocations + entry) so the
// injector never does pointer arithmetic on file contents.
//
// Self-contained on purpose: it defines its own ELF structs and does not include <elf.h>, so it compiles
// on Windows and is unit-tested on a PC (tests/cpp/test_elf_validate.cpp, also under ASan/UBSan).

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

namespace ps5mod {
namespace elfv {

constexpr uint64_t kMaxImage = 16ULL * 1024 * 1024;  // same cap as before
constexpr size_t kPage = 0x4000;
constexpr uint32_t kMaxRelocs = 1u << 20;
constexpr uint32_t kMaxSyms = 1u << 20;
constexpr size_t kMaxNameLen = 512;

enum : uint32_t { K_PT_LOAD = 1, K_PT_DYNAMIC = 2 };
enum : uint64_t { K_DT_NULL = 0, K_DT_PLTRELSZ = 2, K_DT_STRTAB = 5, K_DT_SYMTAB = 6, K_DT_RELA = 7, K_DT_RELASZ = 8,
                  K_DT_STRSZ = 10, K_DT_JMPREL = 23 };
enum : uint32_t { K_R_X86_64_64 = 1, K_R_X86_64_GLOB_DAT = 6, K_R_X86_64_JMP_SLOT = 7, K_R_X86_64_RELATIVE = 8 };
constexpr uint32_t K_SHT_DYNSYM = 11;

struct Reloc {
    uint64_t offset = 0;   // inside image, offset + 8 <= image.size()
    uint32_t type = 0;     // K_R_X86_64_RELATIVE or a symbol relocation
    uint32_t sym = 0;      // index into Model::syms (symbol relocations only)
    int64_t addend = 0;
};

struct Sym {
    std::string name;      // set (NUL-terminated, <= kMaxNameLen) for undefined symbols
    bool defined = false;  // st_shndx != 0: resolves inside the plugin itself
    uint64_t value = 0;
};

struct Model {
    std::vector<uint8_t> image;   // K_PT_LOAD contents at their virtual addresses, page-rounded size
    std::vector<Reloc> relocs;    // validated
    std::vector<Sym> syms;        // indexed by Reloc::sym (only referenced entries are filled in)
    uint64_t entry = 0;           // offset inside image
    uint32_t ignored_relocs = 0;  // relocation types this loader does not apply
};

struct Error {
    std::string code;
    std::string hint;
};

namespace detail {

template <typename T>
inline bool rd(const uint8_t* d, size_t len, uint64_t off, T& out) {
    if (off > len || sizeof(T) > len - off) return false;
    memcpy(&out, d + off, sizeof(T));
    return true;
}
inline bool range_ok(uint64_t off, uint64_t size, uint64_t total) { return off <= total && size <= total - off; }

struct Phdr { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct Dyn { int64_t tag; uint64_t val; };
struct Rela { uint64_t offset; uint64_t info; int64_t addend; };
struct SymE { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Shdr { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; };

inline bool fail(Error& e, const char* code, const std::string& hint) {
    e.code = code;
    e.hint = hint;
    return false;
}

// NUL-terminated string at image[off..limit): fills out, false if out of range or unterminated
inline bool cstr_in(const std::vector<uint8_t>& img, uint64_t off, uint64_t limit, std::string& out) {
    if (limit > img.size()) limit = img.size();
    if (off >= limit) return false;
    uint64_t n = 0;
    while (off + n < limit && n <= kMaxNameLen) {
        if (img[off + n] == 0) { out.assign(reinterpret_cast<const char*>(&img[off]), n); return true; }
        ++n;
    }
    return false;
}

}  // namespace detail

// Finds the embedded ELF inside an FSELF container (magic 0x1D3D154F); *off stays 0 for a plain ELF.
inline bool unwrap_fself(const uint8_t* d, size_t len, size_t* off, Error& e) {
    *off = 0;
    if (len >= 4 && d[0] == 0x4F && d[1] == 0x15 && d[2] == 0x3D && d[3] == 0x1D) {
        for (size_t i = 0x20; i + 64 < len; i += 4) {
            if (d[i] == 0x7F && d[i + 1] == 'E' && d[i + 2] == 'L' && d[i + 3] == 'F') { *off = i; return true; }
        }
        return detail::fail(e, "E_FSELF_PARSE", "FSELF container does not contain an uncompressed ELF64 image");
    }
    return true;
}

// Parses and validates an ELF64 image (plain ELF, no FSELF wrapper).
inline bool parse(const uint8_t* d, size_t len, Model& m, Error& e) {
    using namespace detail;
    m = Model();
    if (!d || len < 64) return fail(e, "E_ELF_INVALID", "File too small for ELF64 header");
    if (memcmp(d, "\x7f" "ELF", 4) != 0 || d[4] != 2 || d[5] != 1) {
        return fail(e, "E_ELF_INVALID", "Not a valid little-endian ELF64 binary");
    }
    uint16_t e_machine = 0, e_phentsize = 0, e_phnum = 0, e_shentsize = 0, e_shnum = 0;
    uint64_t e_entry = 0, e_phoff = 0, e_shoff = 0;
    rd(d, len, 18, e_machine); rd(d, len, 24, e_entry); rd(d, len, 32, e_phoff); rd(d, len, 40, e_shoff);
    rd(d, len, 54, e_phentsize); rd(d, len, 56, e_phnum); rd(d, len, 58, e_shentsize); rd(d, len, 60, e_shnum);
    if (e_machine != 62) return fail(e, "E_ELF_INVALID", "Not an x86-64 ELF");
    if (e_phentsize != 56 || e_phnum == 0 || e_phnum > 64) return fail(e, "E_ELF_INVALID", "Bad program header table");
    if (!range_ok(e_phoff, static_cast<uint64_t>(e_phnum) * 56, len)) {
        return fail(e, "E_ELF_INVALID", "Program header table is outside the file");
    }

    std::vector<Phdr> ph(e_phnum);
    uint64_t max_end = 0;
    for (uint16_t i = 0; i < e_phnum; ++i) {
        Phdr& p = ph[i];
        rd(d, len, e_phoff + i * 56ULL, p.type);
        rd(d, len, e_phoff + i * 56ULL + 4, p.flags);
        rd(d, len, e_phoff + i * 56ULL + 8, p.offset);
        rd(d, len, e_phoff + i * 56ULL + 16, p.vaddr);
        rd(d, len, e_phoff + i * 56ULL + 32, p.filesz);
        rd(d, len, e_phoff + i * 56ULL + 40, p.memsz);
        if (p.type != K_PT_LOAD) continue;
        if (p.filesz > p.memsz) return fail(e, "E_ELF_INVALID", "K_PT_LOAD has p_filesz > p_memsz");
        if (!range_ok(p.offset, p.filesz, len)) return fail(e, "E_ELF_INVALID", "K_PT_LOAD data is outside the file");
        if (p.vaddr > kMaxImage || p.memsz > kMaxImage - p.vaddr) {
            return fail(e, "E_ELF_SIZE", "Invalid K_PT_LOAD span for manual mapping");
        }
        if (p.vaddr + p.memsz > max_end) max_end = p.vaddr + p.memsz;
    }
    if (max_end == 0) return fail(e, "E_ELF_SIZE", "Invalid K_PT_LOAD span for manual mapping");

    const size_t map_len = static_cast<size_t>((max_end + kPage - 1) & ~(kPage - 1));
    m.image.assign(map_len, 0);
    for (const Phdr& p : ph) {
        if (p.type == K_PT_LOAD && p.filesz) memcpy(m.image.data() + p.vaddr, d + p.offset, static_cast<size_t>(p.filesz));
    }

    // K_PT_DYNAMIC
    uint64_t rela = 0, relasz = 0, jmprel = 0, jmprelsz = 0, symtab = 0, strtab = 0, strsz = 0;
    for (const Phdr& p : ph) {
        if (p.type != K_PT_DYNAMIC) continue;
        if (!range_ok(p.offset, p.filesz, len)) return fail(e, "E_ELF_INVALID", "K_PT_DYNAMIC is outside the file");
        for (uint64_t k = 0; (k + 1) * 16 <= p.filesz; ++k) {
            Dyn dy;
            rd(d, len, p.offset + k * 16, dy.tag);
            rd(d, len, p.offset + k * 16 + 8, dy.val);
            if (dy.tag == static_cast<int64_t>(K_DT_NULL)) break;
            switch (dy.tag) {
                case K_DT_RELA: rela = dy.val; break;
                case K_DT_RELASZ: relasz = dy.val; break;
                case K_DT_JMPREL: jmprel = dy.val; break;
                case K_DT_PLTRELSZ: jmprelsz = dy.val; break;
                case K_DT_SYMTAB: symtab = dy.val; break;
                case K_DT_STRTAB: strtab = dy.val; break;
                case K_DT_STRSZ: strsz = dy.val; break;
                default: break;
            }
        }
    }
    if ((symtab && symtab > m.image.size()) || (strtab && strtab > m.image.size())) {
        return fail(e, "E_ELF_INVALID", "K_DT_SYMTAB/K_DT_STRTAB point outside the image");
    }
    uint64_t strlimit = m.image.size();
    if (strtab && strsz && range_ok(strtab, strsz, m.image.size())) strlimit = strtab + strsz;

    auto load_table = [&](uint64_t vaddr, uint64_t size, const char* what) -> bool {
        if (!vaddr || !size) return true;
        if (!range_ok(vaddr, size, m.image.size())) return fail(e, "E_ELF_INVALID", std::string(what) + " table is outside the image");
        uint64_t count = size / 24;
        if (count > kMaxRelocs || m.relocs.size() + count > kMaxRelocs) return fail(e, "E_ELF_INVALID", "Too many relocations");
        for (uint64_t i = 0; i < count; ++i) {
            Rela r;
            const uint64_t at = vaddr + i * 24;
            memcpy(&r.offset, &m.image[at], 8);
            memcpy(&r.info, &m.image[at + 8], 8);
            memcpy(&r.addend, &m.image[at + 16], 8);
            if (!range_ok(r.offset, 8, m.image.size())) return fail(e, "E_ELF_INVALID", "Relocation target is outside the image");
            Reloc o;
            o.offset = r.offset;
            o.type = static_cast<uint32_t>(r.info & 0xFFFFFFFFu);
            o.sym = static_cast<uint32_t>(r.info >> 32);
            o.addend = r.addend;
            if (o.type == K_R_X86_64_RELATIVE) { m.relocs.push_back(o); continue; }
            if (o.type != K_R_X86_64_JMP_SLOT && o.type != K_R_X86_64_GLOB_DAT && o.type != K_R_X86_64_64) { ++m.ignored_relocs; continue; }
            if (!symtab || !strtab) return fail(e, "E_ELF_INVALID", "Symbol relocation without K_DT_SYMTAB/K_DT_STRTAB");
            if (o.sym >= kMaxSyms) return fail(e, "E_ELF_INVALID", "Relocation symbol index out of range");
            const uint64_t sat = symtab + static_cast<uint64_t>(o.sym) * 24;
            if (!range_ok(sat, 24, m.image.size())) return fail(e, "E_ELF_INVALID", "Relocation symbol index is outside the symbol table");
            SymE se;
            memcpy(&se.name, &m.image[sat], 4);
            memcpy(&se.shndx, &m.image[sat + 6], 2);
            memcpy(&se.value, &m.image[sat + 8], 8);
            if (m.syms.size() <= o.sym) m.syms.resize(static_cast<size_t>(o.sym) + 1);
            Sym& s = m.syms[o.sym];
            s.defined = se.shndx != 0;
            s.value = se.value;
            if (!s.defined && s.name.empty()) {
                if (!cstr_in(m.image, strtab + se.name, strlimit, s.name) || s.name.empty()) {
                    return fail(e, "E_ELF_INVALID", "Symbol name is outside the string table or not NUL-terminated");
                }
            }
            m.relocs.push_back(o);
        }
        return true;
    };
    if (!load_table(rela, relasz, "K_DT_RELA")) return false;
    if (!load_table(jmprel, jmprelsz, "K_DT_JMPREL")) return false;

    // Entry point: e_entry, or an exported module_start found through the section headers
    bool has_entry = e_entry != 0;
    uint64_t entry = e_entry;
    if (!has_entry && e_shoff && e_shentsize == 64 && e_shnum > 0 && e_shnum <= 4096 &&
        range_ok(e_shoff, static_cast<uint64_t>(e_shnum) * 64, len)) {
        auto shdr = [&](uint16_t i, Shdr& s) {
            const uint64_t b = e_shoff + i * 64ULL;
            rd(d, len, b + 4, s.type); rd(d, len, b + 24, s.offset); rd(d, len, b + 32, s.size); rd(d, len, b + 40, s.link);
        };
        for (uint16_t i = 0; i < e_shnum && !has_entry; ++i) {
            Shdr s{};
            shdr(i, s);
            if (s.type != K_SHT_DYNSYM || s.link >= e_shnum) continue;
            Shdr str{};
            shdr(static_cast<uint16_t>(s.link), str);
            if (!range_ok(s.offset, s.size, len) || !range_ok(str.offset, str.size, len)) continue;
            uint64_t n = s.size / 24;
            if (n > kMaxSyms) n = kMaxSyms;
            for (uint64_t k = 0; k < n; ++k) {
                uint32_t nm = 0; uint16_t shndx = 0; uint64_t val = 0;
                rd(d, len, s.offset + k * 24, nm);
                rd(d, len, s.offset + k * 24 + 6, shndx);
                rd(d, len, s.offset + k * 24 + 8, val);
                if (shndx == 0 || nm >= str.size || str.size - nm < sizeof("module_start")) continue;
                if (memcmp(d + str.offset + nm, "module_start", sizeof("module_start")) == 0) {
                    entry = val;
                    has_entry = true;
                    break;
                }
            }
        }
    }
    if (!has_entry || entry >= m.image.size()) {
        return fail(e, "E_NO_ENTRY", "Plugin has neither an entry point nor an exported module_start");
    }
    m.entry = entry;
    return true;
}

}  // namespace elfv
}  // namespace ps5mod
