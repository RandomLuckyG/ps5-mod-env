#pragma once

// Pure parsing helpers used by the patch engine: AOB patterns, the PS Patch System / GoldHEN XML format
// (Metadata blocks, Line values, version lists) and AOB matching. No PS5 or filesystem dependency, so they are
// unit-tested on a PC (tests/cpp/test_patch_parse.cpp, also under ASan/UBSan). The code was moved verbatim
// out of injector.cpp; only xml_split_blocks() and the matching helpers are new.

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "common.hpp"

namespace ps5mod {
namespace patchp {

inline bool parse_aob_string(const std::string& aob, std::vector<uint8_t>& pat, std::vector<uint8_t>& mask) {
    pat.clear();
    mask.clear();
    size_t i = 0;
    while (i < aob.size()) {
        while (i < aob.size() && isspace(static_cast<unsigned char>(aob[i]))) ++i;
        if (i >= aob.size()) break;
        size_t j = i;
        while (j < aob.size() && !isspace(static_cast<unsigned char>(aob[j]))) ++j;
        std::string tok = aob.substr(i, j - i);
        if (tok == "?" || tok == "??" || tok == "*") {
            pat.push_back(0);
            mask.push_back(0);
        } else if (tok.size() == 2) {
            int hi = hex_nibble(tok[0]);
            int lo = hex_nibble(tok[1]);
            if (hi < 0 || lo < 0) return false;
            pat.push_back(static_cast<uint8_t>((hi << 4) | lo));
            mask.push_back(1);
        } else {
            return false;
        }
        i = j;
    }
    return !pat.empty();
}

inline std::string xml_attr(const std::string& tag, const char* key) {
    std::string needle = std::string(key) + "=\"";
    size_t p = 0;
    while ((p = tag.find(needle, p)) != std::string::npos) {
        if (p == 0 || isspace(static_cast<unsigned char>(tag[p - 1]))) {
            size_t a = p + needle.size();
            size_t e = tag.find('"', a);
            return e == std::string::npos ? "" : tag.substr(a, e - a);
        }
        p += needle.size();
    }
    return "";
}

inline std::string lower_str(std::string s) {
    for (char& ch : s) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline std::string xml_unescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (s.compare(i, 5, "&amp;") == 0) { o += '&'; i += 4; continue; }
            if (s.compare(i, 4, "&lt;") == 0) { o += '<'; i += 3; continue; }
            if (s.compare(i, 4, "&gt;") == 0) { o += '>'; i += 3; continue; }
            if (s.compare(i, 6, "&quot;") == 0) { o += '"'; i += 5; continue; }
            if (s.compare(i, 6, "&apos;") == 0) { o += '\''; i += 5; continue; }
        }
        o += s[i];
    }
    return o;
}

// "01.000.021" vs "01.00": numeric segments with trailing zero segments ignored
inline bool app_ver_equal(const std::string& a, const std::string& b) {
    auto segs = [](const std::string& s) {
        std::vector<long> v;
        size_t i = 0;
        while (i <= s.size()) {
            size_t j = s.find('.', i);
            if (j == std::string::npos) j = s.size();
            v.push_back(strtol(s.substr(i, j - i).c_str(), nullptr, 10));
            i = j + 1;
        }
        while (!v.empty() && v.back() == 0) v.pop_back();
        return v;
    };
    return segs(a) == segs(b);
}

// AppVer may list several versions ("01.00,01.01"); "mask" means any version
inline bool app_ver_list_matches(const std::string& list, const std::string& have) {
    if (list.empty() || have.empty()) return true;
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() && (list[i] == ',' || list[i] == ';' || list[i] == '|' || isspace(static_cast<unsigned char>(list[i])))) ++i;
        size_t j = i;
        while (j < list.size() && !(list[j] == ',' || list[j] == ';' || list[j] == '|' || isspace(static_cast<unsigned char>(list[j])))) ++j;
        if (j > i) {
            std::string v = list.substr(i, j - i);
            if (lower_str(v) == "mask" || app_ver_equal(v, have)) return true;
        }
        i = j;
    }
    return false;
}

inline bool xml_number(const std::string& in, bool is_signed_ok, uint64_t& out) {
    std::string v;
    for (char ch : in) if (!isspace(static_cast<unsigned char>(ch))) v.push_back(ch);
    if (v.empty()) return false;
    int base = 10;
    if (v[0] == '$' || v[0] == '#') { v = v.substr(1); base = 16; }
    else if (v.size() > 1 && v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) base = 16;
    if (v.empty()) return false;
    char* end = nullptr;
    errno = 0;
    if (is_signed_ok && base == 10 && v[0] == '-') out = static_cast<uint64_t>(strtoll(v.c_str(), &end, 10));
    else out = strtoull(v.c_str(), &end, base);
    return end && *end == '\0' && errno == 0;
}

inline std::string xml_unescape_text(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { o += s[i]; continue; }
        char n = s[++i];
        if (n == 'n') o += '\n';
        else if (n == 't') o += '\t';
        else if (n == 'r') o += '\r';
        else if (n == '0') o += '\0';
        else if (n == '\\') o += '\\';
        else if (n == 'x' && i + 2 < s.size() + 0 && isxdigit(static_cast<unsigned char>(s[i + 1])) && isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            o += static_cast<char>(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else o += n;
    }
    return o;
}

inline bool xml_hex_bytes(const std::string& val, std::vector<uint8_t>& out) {
    std::string h;
    for (char ch : val) if (!isspace(static_cast<unsigned char>(ch)) && ch != ',') h.push_back(ch);
    if (h.size() > 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h = h.substr(2);
    return hex_decode(h, out) && !out.empty();
}

// Value of a <Line> as bytes (little endian). "mask" / "mask_jump32" are handled by the caller.
inline bool xml_line_bytes(const std::string& type, const std::string& val, std::vector<uint8_t>& out) {
    out.clear();
    std::string t = lower_str(type);
    auto num = [&](size_t nbytes) {
        uint64_t v = 0;
        if (!xml_number(val, true, v)) return false;
        for (size_t i = 0; i < nbytes; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
        return true;
    };
    if (t == "byte") return num(1);
    if (t == "bytes16") return num(2);
    if (t == "bytes32") return num(4);
    if (t == "bytes64") return num(8);
    if (t == "bytes") return xml_hex_bytes(val, out);
    if (t == "float32") { float f = strtof(val.c_str(), nullptr); out.resize(4); memcpy(out.data(), &f, 4); return true; }
    if (t == "float64") { double d = strtod(val.c_str(), nullptr); out.resize(8); memcpy(out.data(), &d, 8); return true; }
    if (t == "utf8") { std::string u = xml_unescape_text(val); out.assign(u.begin(), u.end()); return !out.empty(); }
    if (t == "utf16") {
        std::string u = xml_unescape_text(val);
        for (unsigned char ch : u) { out.push_back(ch); out.push_back(0); }
        return !out.empty();
    }
    return false;
}

struct XmlBlock {
    std::string file, name, title, note, author, patch_ver, app_ver, app_elf, enabled_attr, body;
    uint64_t image_base = 0x400000;
    size_t lines = 0;
};

inline bool xml_is_ps_title(const std::string& tid) {
    return tid.size() >= 4 && (tid.compare(0, 4, "PPSA") == 0 || tid.compare(0, 4, "CUSA") == 0 ||
                               tid.compare(0, 4, "PPSB") == 0 || tid.compare(0, 4, "CUSB") == 0);
}

inline bool xml_elf_is_eboot(const std::string& elf) {
    std::string e = lower_str(elf);
    return e.empty() || e == "eboot.bin" || e == "eboot";
}

// Splits one XML file into its <Metadata> blocks (and the legacy bare <PatchLine> form), appending to out.
// `path` is only recorded in each block.
inline void xml_split_blocks(const std::string& xml, const std::string& path, std::vector<XmlBlock>& out) {
        size_t mp = 0;
        bool any = false;
        while ((mp = xml.find("<Metadata", mp)) != std::string::npos) {
            size_t te = xml.find('>', mp);
            size_t me = xml.find("</Metadata>", te == std::string::npos ? mp : te);
            if (te == std::string::npos || me == std::string::npos) break;
            std::string tag = xml.substr(mp, te - mp);
            XmlBlock b;
            b.file = path;
            b.name = xml_unescape(xml_attr(tag, "Name"));
            b.title = xml_unescape(xml_attr(tag, "Title"));
            b.note = xml_unescape(xml_attr(tag, "Note"));
            b.author = xml_unescape(xml_attr(tag, "Author"));
            b.patch_ver = xml_attr(tag, "PatchVer");
            b.app_ver = xml_attr(tag, "AppVer");
            b.app_elf = xml_attr(tag, "AppElf");
            b.enabled_attr = lower_str(xml_attr(tag, "isEnabled"));
            std::string ib = xml_attr(tag, "ImageBase");
            uint64_t ibv = 0;
            if (!ib.empty() && xml_number(ib, false, ibv) && ibv) b.image_base = ibv;
            b.body = xml.substr(te + 1, me - te - 1);
            for (size_t p = 0; (p = b.body.find("<Line", p)) != std::string::npos; ++p) ++b.lines;
            for (size_t p = 0; (p = b.body.find("<PatchLine", p)) != std::string::npos; ++p) ++b.lines;
            out.push_back(std::move(b));
            any = true;
            mp = me + 11;
        }
        if (!any && xml.find("<PatchLine") != std::string::npos) {   // bare legacy file
            XmlBlock b;
            b.file = path;
            b.name = path.substr(path.rfind('/') + 1);
            b.body = xml;
            b.enabled_attr = "true";
            for (size_t p = 0; (p = b.body.find("<PatchLine", p)) != std::string::npos; ++p) ++b.lines;
            out.push_back(std::move(b));
        }
}

// True if pattern/mask match buf at pos (mask[j] == 0 means wildcard). buf must hold pos + pattern.size() bytes.
inline bool aob_match_at(const uint8_t* buf, size_t pos, const std::vector<uint8_t>& pattern,
                         const std::vector<uint8_t>& mask) {
    for (size_t j = 0; j < pattern.size(); ++j) {
        if (mask[j] && buf[pos + j] != pattern[j]) return false;
    }
    return true;
}

}  // namespace patchp
}  // namespace ps5mod
