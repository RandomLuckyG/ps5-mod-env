#pragma once

// Mod packages: manifest, conflict detection, journaled install and rollback.
//
// Pure logic with an injected file system (FsOps) so every failure path is tested on a PC
// (tests/cpp/test_mod_package.cpp: fault injection at every operation, simulated crash + recover).
//
// Layout on the console:
//   /data/mods/<id>/mod.json + payload       the package, uploaded by FTP/HTTP
//   /data/ps5_mod_env/mods/journal/<id>.json what an enabled mod changed (write-ahead: updated BEFORE each change)
//   /data/ps5_mod_env/mods/backups/<id>/<n>  originals replaced by the mod
//
// Rules: every destination passes the daemon's write whitelist and is not inside the daemon's own state
// directory or another package; nothing is changed before validation and conflict checks pass; any failure rolls
// everything back; a crash is repaired by recover(). Plugins are never injected here, and the "vfs" entries are
// applied to a running game only when config "vfs_apply" is on (see docs/FIXED_LIMITATIONS.md item 2).

#include <stdint.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "common.hpp"
#include "patch_parse.hpp"
#include "path_policy.hpp"

namespace ps5mod {
namespace modpkg {
using namespace ps5mod::patchp;

// ---------------------------------------------------------------------------------------------
// Validation helpers
// ---------------------------------------------------------------------------------------------
inline bool valid_id(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!(alnum || (i > 0 && (c == '.' || c == '-' || c == '_')))) return false;
    }
    return s.find("..") == std::string::npos;
}

// 1 to 4 numeric components, e.g. "1", "1.2", "01.002.001"
inline bool parse_version(const std::string& s, std::vector<uint32_t>& out) {
    out.clear();
    size_t i = 0;
    while (true) {
        size_t j = i;
        uint64_t v = 0;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') {
            v = v * 10 + static_cast<uint64_t>(s[j] - '0');
            if (++j - i > 9) return false;
        }
        if (j == i) return false;
        out.push_back(static_cast<uint32_t>(v));
        if (out.size() > 4) return false;
        if (j == s.size()) return true;
        if (s[j] != '.') return false;
        i = j + 1;
    }
}

inline int compare_version(const std::string& a, const std::string& b) {
    std::vector<uint32_t> x, y;
    parse_version(a, x);
    parse_version(b, y);
    size_t n = x.size() > y.size() ? x.size() : y.size();
    for (size_t i = 0; i < n; ++i) {
        uint32_t p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

inline bool valid_title_id(const std::string& t) {
    if (t.size() != 9) return false;
    if (t.compare(0, 4, "PPSA") != 0 && t.compare(0, 4, "CUSA") != 0) return false;
    for (size_t i = 4; i < 9; ++i) if (t[i] < '0' || t[i] > '9') return false;
    return true;
}

// Relative path inside a package: no leading '/', no "..", no backslash, no NUL, no drive letters.
inline bool safe_rel(const std::string& p) {
    if (p.empty() || p.size() > 200 || p[0] == '/') return false;
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        std::string seg = p.substr(i, j - i);
        if (seg.empty() || seg == "." || seg == "..") return false;
        i = j + 1;
    }
    for (char c : p) if (c == '\0' || c == '\\' || c == ':') return false;
    return true;
}

// A destination a mod may write: the daemon's whitelist, minus its own state and the package area.
inline bool dest_allowed(const std::string& raw, std::string& canon, std::string& why) {
    if (!path_policy::write_allowed(raw, canon, why)) return false;
    if (path_policy::has_prefix_dir(canon, "/data/ps5_mod_env")) { why = "destination is inside the daemon's state directory"; return false; }
    if (path_policy::has_prefix_dir(canon, "/data/mods")) { why = "destination is inside the package area (/data/mods)"; return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------
// Manifest
// ---------------------------------------------------------------------------------------------
struct FileEntry { std::string src, dest; };
struct PatchRef { std::string xml, title_id; };
struct Dependency { std::string id, min_version; };
struct VfsEntry { std::string from, to; };

struct Manifest {
    int schema = 0;
    std::string id, name, version, plugin;
    std::vector<std::string> title_ids, game_versions;
    std::vector<PatchRef> patches;
    std::vector<FileEntry> files;
    std::vector<Dependency> deps;
    std::vector<VfsEntry> vfs;
};

inline bool parse_manifest(const std::string& text, Manifest& m, std::vector<std::string>& errors) {
    errors.clear();
    m = Manifest();
    if (text.size() > 256 * 1024) { errors.push_back("mod.json is larger than 256 KB"); return false; }
    JsonVal j;
    size_t pos = 0;
    if (!parse_json_pos(text, j, &pos) || j.type != JsonVal::Object) {
        errors.push_back("mod.json is not a JSON object");
        return false;
    }
    auto err = [&](const std::string& s) { if (errors.size() < 40) errors.push_back(s); };
    m.schema = static_cast<int>(j.i64("schema", 0));
    if (m.schema != 1) err("schema must be 1");
    m.id = j.str("id");
    if (!valid_id(m.id)) err("id must be 1-48 chars of a-z 0-9 . - _ (starting with a letter or digit)");
    m.name = j.str("name", m.id);
    if (m.name.size() > 100) err("name is longer than 100 characters");
    m.version = j.str("version");
    { std::vector<uint32_t> v; if (!parse_version(m.version, v)) err("version must look like 1.2.3 (1-4 numeric parts)"); }

    auto str_list = [&](const char* key, std::vector<std::string>& out, size_t max) {
        const JsonVal* a = j.get(key);
        if (!a) return;
        if (a->type != JsonVal::Array || a->aval.size() > max) { err(std::string(key) + " must be an array (max " + std::to_string(max) + ")"); return; }
        for (const auto& e : a->aval) {
            if (e.type != JsonVal::String) { err(std::string(key) + " must contain strings"); return; }
            out.push_back(e.sval);
        }
    };
    str_list("title_ids", m.title_ids, 16);
    str_list("game_versions", m.game_versions, 64);
    if (m.title_ids.empty()) err("title_ids must list at least one title (e.g. PPSA01234)");
    for (const auto& t : m.title_ids) if (!valid_title_id(t)) err("bad title id: " + t);
    for (const auto& v : m.game_versions) { std::vector<uint32_t> x; if (!parse_version(v, x)) err("bad game version: " + v); }

    if (const JsonVal* a = j.get("patches")) {
        if (a->type != JsonVal::Array || a->aval.size() > 64) err("patches must be an array (max 64)");
        else for (const auto& e : a->aval) {
            PatchRef p{e.str("xml"), e.str("title_id")};
            if (!safe_rel(p.xml)) err("patch xml path is not a safe relative path: " + p.xml);
            else if (p.xml.size() < 5 || p.xml.compare(p.xml.size() - 4, 4, ".xml") != 0) err("patch file must end in .xml: " + p.xml);
            bool known = false;
            for (const auto& t : m.title_ids) if (t == p.title_id) known = true;
            if (!known) err("patch title_id must be one of title_ids: " + p.title_id);
            m.patches.push_back(p);
        }
    }
    if (const JsonVal* pl = j.get("plugin")) {
        if (pl->type != JsonVal::String || !safe_rel(pl->sval)) err("plugin must be a safe relative path");
        else m.plugin = pl->sval;
    }
    if (const JsonVal* a = j.get("files")) {
        if (a->type != JsonVal::Array || a->aval.size() > 512) err("files must be an array (max 512)");
        else for (const auto& e : a->aval) {
            FileEntry f{e.str("src"), e.str("dest")};
            std::string canon, why;
            if (!safe_rel(f.src)) err("file src is not a safe relative path: " + f.src);
            else if (!dest_allowed(f.dest, canon, why)) err("file dest " + f.dest + ": " + why);
            else f.dest = canon;
            m.files.push_back(f);
        }
    }
    if (const JsonVal* a = j.get("dependencies")) {
        if (a->type != JsonVal::Array || a->aval.size() > 32) err("dependencies must be an array (max 32)");
        else for (const auto& e : a->aval) {
            Dependency d{e.str("id"), e.str("min_version", "0")};
            std::vector<uint32_t> v;
            if (!valid_id(d.id) || !parse_version(d.min_version, v)) err("bad dependency: " + d.id);
            if (d.id == m.id) err("a mod cannot depend on itself");
            m.deps.push_back(d);
        }
    }
    if (const JsonVal* a = j.get("vfs")) {
        if (a->type != JsonVal::Array || a->aval.size() > 128) err("vfs must be an array (max 128)");
        else for (const auto& e : a->aval) {
            VfsEntry v{e.str("from"), e.str("to")};
            std::string canon, why;
            if (v.from.empty() || v.from[0] != '/' || v.from.find("..") != std::string::npos) err("vfs from must be an absolute path without ..: " + v.from);
            if (!dest_allowed(v.to, canon, why) && !path_policy::has_prefix_dir(v.to, "/data/mods")) err("vfs to " + v.to + ": " + why);
            m.vfs.push_back(v);
        }
    }
    if (m.files.empty() && m.patches.empty() && m.plugin.empty() && m.vfs.empty()) err("the package contains nothing (no files, patches, plugin or vfs)");
    return errors.empty();
}

// ---------------------------------------------------------------------------------------------
// File system abstraction
// ---------------------------------------------------------------------------------------------
struct FsOps {
    std::function<bool(const std::string&)> exists;
    std::function<bool(const std::string&, std::string&)> read_text;                    // small files only
    std::function<bool(const std::string&, const std::string&)> write_text;             // atomic, creates parents
    std::function<bool(const std::string&, const std::string&, std::string&)> copy;     // atomic, creates parents
    std::function<bool(const std::string&)> remove;                                     // true when gone afterwards
    std::function<bool(const std::string&, std::vector<std::string>&)> list;            // names in a directory
    // Optional: the path with symlinks resolved (deepest existing ancestor resolved, the rest appended). When set, every
    // package file and destination is checked after resolution, so a symlink cannot lead a copy out of the whitelist.
    std::function<bool(const std::string&, std::string&)> canon;
};

// ---------------------------------------------------------------------------------------------
// Journal
// ---------------------------------------------------------------------------------------------
struct JEntry {
    std::string dest, backup, state;  // state: planned | backed_up | writing | written | restored
    bool had_original = false;
};
struct Range {
    std::string title_id, app_ver, bytes_hex;
    uint64_t start = 0;  // link-time address
};
struct Journal {
    std::string id, version, state;  // state: installing | enabled | rolling_back | rollback_failed
    std::vector<JEntry> entries;
    std::vector<Range> ranges;
    std::vector<std::string> vfs, deps;
    std::vector<std::string> vfs_to;   // replacement path of vfs[i] (older journals have none)
    std::vector<std::string> titles;   // title_ids of the manifest: the redirects apply to these games only
};

inline std::string journal_to_json(const Journal& j) {
    std::string s = "{\"id\":" + json_str(j.id) + ",\"version\":" + json_str(j.version) + ",\"state\":" + json_str(j.state) + ",\"entries\":[";
    for (size_t i = 0; i < j.entries.size(); ++i) {
        const auto& e = j.entries[i];
        if (i) s += ",";
        s += "{\"dest\":" + json_str(e.dest) + ",\"backup\":" + json_str(e.backup) + ",\"state\":" + json_str(e.state) +
             ",\"had_original\":" + (e.had_original ? "true" : "false") + "}";
    }
    s += "],\"ranges\":[";
    for (size_t i = 0; i < j.ranges.size(); ++i) {
        const auto& r = j.ranges[i];
        if (i) s += ",";
        s += "{\"title_id\":" + json_str(r.title_id) + ",\"app_ver\":" + json_str(r.app_ver) + ",\"start\":" + json_str(hex_u64(r.start)) +
             ",\"bytes\":" + json_str(r.bytes_hex) + "}";
    }
    s += "],\"vfs\":[";
    for (size_t i = 0; i < j.vfs.size(); ++i) s += (i ? "," : "") + json_str(j.vfs[i]);
    s += "],\"vfs_to\":[";
    for (size_t i = 0; i < j.vfs_to.size(); ++i) s += (i ? "," : "") + json_str(j.vfs_to[i]);
    s += "],\"titles\":[";
    for (size_t i = 0; i < j.titles.size(); ++i) s += (i ? "," : "") + json_str(j.titles[i]);
    s += "],\"deps\":[";
    for (size_t i = 0; i < j.deps.size(); ++i) s += (i ? "," : "") + json_str(j.deps[i]);
    s += "]}";
    return s;
}

inline bool journal_from_json(const std::string& text, Journal& j) {
    JsonVal v;
    if (!parse_json(text, v) || v.type != JsonVal::Object) return false;
    j = Journal();
    j.id = v.str("id");
    j.version = v.str("version");
    j.state = v.str("state");
    if (!valid_id(j.id)) return false;
    if (const JsonVal* a = v.get("entries")) for (const auto& e : a->aval) {
        JEntry x;
        x.dest = e.str("dest"); x.backup = e.str("backup"); x.state = e.str("state"); x.had_original = e.boolean("had_original");
        j.entries.push_back(x);
    }
    if (const JsonVal* a = v.get("ranges")) for (const auto& e : a->aval) {
        Range r;
        r.title_id = e.str("title_id"); r.app_ver = e.str("app_ver"); r.bytes_hex = e.str("bytes");
        r.start = static_cast<uint64_t>(strtoull(e.str("start").c_str(), nullptr, 16));
        j.ranges.push_back(r);
    }
    if (const JsonVal* a = v.get("vfs")) for (const auto& e : a->aval) j.vfs.push_back(e.sval);
    if (const JsonVal* a = v.get("vfs_to")) for (const auto& e : a->aval) j.vfs_to.push_back(e.sval);
    if (const JsonVal* a = v.get("titles")) for (const auto& e : a->aval) j.titles.push_back(e.sval);
    if (const JsonVal* a = v.get("deps")) for (const auto& e : a->aval) j.deps.push_back(e.sval);
    return true;
}

// Redirects of the ENABLED mods that list this title: (from, to) pairs in journal order. A journal written before
// "vfs_to" existed has no targets and contributes nothing.
inline std::vector<std::pair<std::string, std::string>> enabled_vfs_for_title(const std::vector<Journal>& journals,
                                                                              const std::string& title_id) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& j : journals) {
        if (j.state != "enabled" || j.vfs.size() != j.vfs_to.size()) continue;
        bool match = false;
        for (const auto& t : j.titles) if (t == title_id) match = true;
        if (!match) continue;
        for (size_t i = 0; i < j.vfs.size(); ++i) out.emplace_back(j.vfs[i], j.vfs_to[i]);
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Patch ranges (for conflict detection)
// ---------------------------------------------------------------------------------------------
inline std::string bytes_to_hex(const std::vector<uint8_t>& b) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (uint8_t c : b) { s.push_back(d[c >> 4]); s.push_back(d[c & 15]); }
    return s;
}

// Fixed-address lines of one patch file as (title, AppVer, start, bytes). mask/mask_jump32 lines have no fixed
// address and are not part of the overlap check.
inline void collect_ranges(const std::string& xml, const std::string& title_id, std::vector<Range>& out) {
    std::vector<XmlBlock> blocks;
    xml_split_blocks(xml, "", blocks);
    for (const auto& blk : blocks) {
        size_t pos = 0;
        while (pos < blk.body.size()) {
            size_t at = blk.body.find("<Line", pos);
            if (at == std::string::npos) break;
            size_t end = blk.body.find("/>", at);
            if (end == std::string::npos) break;
            std::string tag = blk.body.substr(at, end - at);
            pos = end + 2;
            std::string type = lower_str(xml_attr(tag, "Type"));
            if (type == "mask" || type == "mask_jump32") continue;
            uint64_t addr = 0;
            std::vector<uint8_t> b;
            if (!xml_number(xml_unescape(xml_attr(tag, "Address")), false, addr)) continue;
            if (!xml_line_bytes(type, xml_unescape(xml_attr(tag, "Value")), b) || b.empty()) continue;
            Range r;
            r.title_id = title_id;
            r.app_ver = blk.app_ver;
            r.start = addr - blk.image_base + 0x400000;  // normalise to the default base so bases compare
            r.bytes_hex = bytes_to_hex(b);
            out.push_back(r);
        }
    }
}

// True when two ranges of the same title/version overlap and disagree on a byte they both write.
inline bool ranges_conflict(const Range& a, const Range& b) {
    if (a.title_id != b.title_id || a.app_ver != b.app_ver) return false;
    uint64_t al = a.bytes_hex.size() / 2, bl = b.bytes_hex.size() / 2;
    uint64_t lo = a.start > b.start ? a.start : b.start;
    uint64_t hi = (a.start + al) < (b.start + bl) ? (a.start + al) : (b.start + bl);
    if (lo >= hi) return false;
    for (uint64_t p = lo; p < hi; ++p) {
        size_t ia = static_cast<size_t>(p - a.start) * 2, ib = static_cast<size_t>(p - b.start) * 2;
        if (a.bytes_hex.compare(ia, 2, b.bytes_hex, ib, 2) != 0) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Manager
// ---------------------------------------------------------------------------------------------
struct Result {
    bool ok = false;
    std::string code, message;
    std::vector<std::string> details;
};

struct InstallOptions {
    std::string app_ver;  // version of the running game, "" = unknown (then only a warning)
    bool force = false;   // ignore game-version mismatch
};

class ModManager {
public:
    ModManager(FsOps fs, std::string pkg_root = "/data/mods", std::string state_root = "/data/ps5_mod_env/mods")
        : fs_(std::move(fs)), pkg_root_(std::move(pkg_root)), state_root_(std::move(state_root)) {}

    std::string manifest_path(const std::string& id) const { return pkg_root_ + "/" + id + "/mod.json"; }
    std::string journal_path(const std::string& id) const { return state_root_ + "/journal/" + id + ".json"; }

    bool load_manifest(const std::string& id, Manifest& m, std::vector<std::string>& errors) const {
        if (!valid_id(id)) { errors.push_back("bad mod id"); return false; }
        std::string text;
        if (!fs_.read_text(manifest_path(id), text)) { errors.push_back("mod.json not found or unreadable in " + pkg_root_ + "/" + id); return false; }
        if (!parse_manifest(text, m, errors)) return false;
        if (m.id != id) { errors.push_back("mod.json id \"" + m.id + "\" does not match the folder name \"" + id + "\""); return false; }
        return true;
    }

    bool load_journal(const std::string& id, Journal& j) const {
        std::string text;
        return valid_id(id) && fs_.read_text(journal_path(id), text) && journal_from_json(text, j) && j.id == id;
    }

    std::vector<Journal> all_journals() const {
        std::vector<Journal> out;
        std::vector<std::string> names;
        if (!fs_.list(state_root_ + "/journal", names)) return out;
        for (const auto& n : names) {
            if (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
            Journal j;
            if (load_journal(n.substr(0, n.size() - 5), j)) out.push_back(j);
        }
        return out;
    }

    // Checks everything install() would check, changing nothing.
    Result validate(const std::string& id, const InstallOptions& opt = InstallOptions()) const {
        Plan plan;
        return make_plan(id, opt, plan);
    }

    Result install(const std::string& id, const InstallOptions& opt = InstallOptions()) {
        Journal existing;
        if (load_journal(id, existing)) {
            if (existing.state == "enabled") return fail("E_MOD_ENABLED", "mod is already enabled");
            return fail("E_MOD_INTERRUPTED", "an earlier install/rollback of this mod did not finish: run recover first");
        }
        Plan plan;
        Result pr = make_plan(id, opt, plan);
        if (!pr.ok) return pr;

        Journal j;
        j.id = id;
        j.version = plan.m.version;
        j.state = "installing";
        j.ranges = plan.ranges;
        for (const auto& v : plan.m.vfs) { j.vfs.push_back(v.from); j.vfs_to.push_back(v.to); }
        j.titles = plan.m.title_ids;
        for (const auto& d : plan.m.deps) j.deps.push_back(d.id);
        for (size_t i = 0; i < plan.copies.size(); ++i) {
            JEntry e;
            e.dest = plan.copies[i].second;
            e.state = "planned";
            j.entries.push_back(e);
        }
        if (!save(j)) return fail("E_MOD_JOURNAL", "cannot write the journal; nothing was changed");

        std::vector<std::string> errs;
        for (size_t i = 0; i < plan.copies.size(); ++i) {
            JEntry& e = j.entries[i];
            e.had_original = fs_.exists(e.dest);
            if (e.had_original) e.backup = state_root_ + "/backups/" + id + "/" + std::to_string(i);
            if (!save(j)) { errs.push_back("journal write failed"); break; }
            std::string cerr;
            std::string prob = real_path_problem(plan.copies[i].first, pkg_root_ + "/" + id, e.dest);
            if (!prob.empty()) { errs.push_back(prob); break; }
            if (e.had_original) {
                if (!fs_.copy(e.dest, e.backup, cerr)) { errs.push_back("backup of " + e.dest + " failed: " + cerr); break; }
                e.state = "backed_up";
                if (!save(j)) { errs.push_back("journal write failed"); break; }
            }
            e.state = "writing";
            if (!save(j)) { errs.push_back("journal write failed"); break; }
            if (!fs_.copy(plan.copies[i].first, e.dest, cerr)) { errs.push_back("copy to " + e.dest + " failed: " + cerr); break; }
            e.state = "written";
            if (!save(j)) { errs.push_back("journal write failed"); break; }
        }
        if (!errs.empty()) {
            std::vector<std::string> rb = rollback(j);
            Result r = fail("E_MOD_INSTALL_FAILED", "install failed and was rolled back");
            r.details = errs;
            for (const auto& s : rb) r.details.push_back("rollback: " + s);
            if (!rb.empty()) r.message = "install failed; rollback was INCOMPLETE (see details), run recover";
            return r;
        }
        j.state = "enabled";
        if (!save(j)) {
            rollback(j);
            return fail("E_MOD_JOURNAL", "cannot finalise the journal; rolled back");
        }
        Result r;
        r.ok = true;
        r.code = "OK";
        r.message = "installed " + id + " " + plan.m.version;
        r.details = plan.warnings;
        if (!plan.m.plugin.empty()) r.details.push_back("plugin " + pkg_root_ + "/" + id + "/" + plan.m.plugin + " is NOT injected automatically: use /sprx/inject");
        if (!plan.m.vfs.empty()) r.details.push_back("vfs redirects are applied to a running game only when config.json has \"vfs_apply\": true (default false)");
        return r;
    }

    Result disable(const std::string& id, bool force = false) {
        Journal j;
        if (!load_journal(id, j)) return fail("E_MOD_NOT_ENABLED", "mod is not enabled (no journal)");
        if (!force) {
            std::vector<std::string> users;
            for (const auto& o : all_journals()) {
                if (o.id == id) continue;
                for (const auto& d : o.deps) if (d == id) users.push_back(o.id);
            }
            if (!users.empty()) {
                Result r = fail("E_MOD_DEPENDENTS", "other enabled mods depend on this one");
                r.details = users;
                return r;
            }
        }
        // Persist "rolling_back" BEFORE the first file is restored. Otherwise a crash half way leaves a journal that still
        // says "enabled" with some files already restored, and recover() would skip it (half-disabled mod).
        j.state = "rolling_back";
        if (!save(j)) return fail("E_MOD_JOURNAL", "cannot write the journal; nothing was changed");
        std::vector<std::string> rb = rollback(j);
        if (!rb.empty()) {
            j.state = "rollback_failed";
            save(j);
            Result r = fail("E_MOD_ROLLBACK_INCOMPLETE", "some files could not be restored; the journal is kept, run recover to retry");
            r.details = rb;
            return r;
        }
        Result r;
        r.ok = true;
        r.code = "OK";
        r.message = "disabled " + id;
        return r;
    }

    // Repairs every interrupted install or rollback.
    Result recover() {
        Result r;
        r.ok = true;
        r.code = "OK";
        r.message = "nothing to recover";
        for (auto j : all_journals()) {
            if (j.state == "enabled") continue;
            std::vector<std::string> rb = rollback(j);
            if (!rb.empty()) {
                j.state = "rollback_failed";
                save(j);
                r.ok = false;
                r.code = "E_MOD_ROLLBACK_INCOMPLETE";
                r.message = "some rollbacks are incomplete";
                for (const auto& s : rb) r.details.push_back(j.id + ": " + s);
            } else {
                r.details.push_back("rolled back " + j.id);
                if (r.ok) r.message = "recovered";
            }
        }
        return r;
    }

private:
    struct Plan {
        Manifest m;
        std::vector<std::pair<std::string, std::string>> copies;  // absolute src, dest
        std::vector<Range> ranges;
        std::vector<std::string> warnings;
    };

    FsOps fs_;
    std::string pkg_root_, state_root_;

    static Result fail(const std::string& code, const std::string& msg) {
        Result r;
        r.ok = false;
        r.code = code;
        r.message = msg;
        return r;
    }

    // After symlink resolution a destination must still pass the write policy, and a package file must still be
    // inside its own package folder. Returns "" when fine, else the reason.
    std::string real_path_problem(const std::string& src, const std::string& pkg_dir, const std::string& dest) const {
        if (!fs_.canon) return "";
        std::string rs, rd, rp, canon, why;
        if (!src.empty()) {
            if (!fs_.canon(src, rs) || !fs_.canon(pkg_dir, rp)) return "cannot resolve " + src;
            if (rs.compare(0, rp.size() + 1, rp + "/") != 0) return "package file " + src + " resolves outside its package (" + rs + ")";
        }
        if (!dest.empty()) {
            if (!fs_.canon(dest, rd)) return "cannot resolve " + dest;
            if (!dest_allowed(rd, canon, why)) return "destination " + dest + " resolves to " + rd + ": " + why;
        }
        return "";
    }

    bool save(const Journal& j) { return fs_.write_text(journal_path(j.id), journal_to_json(j)); }

    Result make_plan(const std::string& id, const InstallOptions& opt, Plan& plan) const {
        std::vector<std::string> errs;
        if (!load_manifest(id, plan.m, errs)) {
            Result r = fail("E_MOD_INVALID", "manifest is invalid");
            r.details = errs;
            return r;
        }
        const Manifest& m = plan.m;
        if (!m.game_versions.empty()) {
            bool known = false;
            for (const auto& v : m.game_versions) if (!opt.app_ver.empty() && compare_version(v, opt.app_ver) == 0) known = true;
            if (opt.app_ver.empty()) plan.warnings.push_back("game version unknown: not checked against game_versions");
            else if (!known && !opt.force) {
                Result r = fail("E_MOD_VERSION", "this mod does not list the running game version " + opt.app_ver);
                r.details = m.game_versions;
                return r;
            }
        }
        for (const auto& d : m.deps) {
            Journal dj;
            if (!load_journal(d.id, dj) || dj.state != "enabled") errs.push_back("dependency not enabled: " + d.id);
            else if (compare_version(dj.version, d.min_version) < 0) errs.push_back("dependency " + d.id + " is " + dj.version + ", needs >= " + d.min_version);
        }
        if (!errs.empty()) {
            Result r = fail("E_MOD_DEPENDENCY", "dependencies are not satisfied");
            r.details = errs;
            return r;
        }
        std::string base = pkg_root_ + "/" + id + "/";
        std::set<std::string> dests;
        auto add_copy = [&](const std::string& src_rel, const std::string& dest) {
            if (!dests.insert(dest).second) { errs.push_back("two entries write the same destination: " + dest); return; }
            if (!fs_.exists(base + src_rel)) { errs.push_back("missing file in the package: " + src_rel); return; }
            std::string prob = real_path_problem(base + src_rel, pkg_root_ + "/" + id, dest);
            if (!prob.empty()) { errs.push_back(prob); return; }
            plan.copies.push_back({base + src_rel, dest});
        };
        for (const auto& f : m.files) add_copy(f.src, f.dest);
        for (const auto& p : m.patches) {
            bool orbis = p.title_id.compare(0, 4, "CUSA") == 0 || p.title_id.compare(0, 4, "CUSB") == 0;
            std::string dir = orbis ? "/data/user/patches/xml_orbis/" : "/data/user/patches/xml_prospero/";
            size_t slash = p.xml.rfind('/');
            std::string stem = p.xml.substr(slash == std::string::npos ? 0 : slash + 1);
            add_copy(p.xml, dir + p.title_id + "__" + id + "__" + stem);
            std::string text;
            if (!fs_.read_text(base + p.xml, text)) errs.push_back("cannot read patch file " + p.xml + " (missing or over 1 MB)");
            else collect_ranges(text, p.title_id, plan.ranges);
        }
        if (!m.plugin.empty() && !fs_.exists(base + m.plugin)) errs.push_back("plugin file missing in the package: " + m.plugin);
        if (!errs.empty()) {
            Result r = fail("E_MOD_INVALID", "package content is incomplete");
            r.details = errs;
            return r;
        }
        // conflicts with every other enabled (or half-installed) mod
        for (const auto& o : all_journals()) {
            if (o.id == id) continue;
            for (const auto& e : o.entries) if (dests.count(e.dest)) errs.push_back("destination " + e.dest + " is already managed by mod " + o.id);
            for (const auto& a : plan.ranges) for (const auto& b : o.ranges)
                if (ranges_conflict(a, b)) errs.push_back("patch bytes at " + hex_u64(a.start) + " (" + a.title_id + " AppVer " + a.app_ver + ") overlap mod " + o.id + " with different values");
            for (const auto& v : m.vfs) for (const auto& ov : o.vfs) if (v.from == ov) errs.push_back("vfs path " + v.from + " is already redirected by mod " + o.id);
        }
        // disagreement inside this package
        for (size_t i = 0; i < plan.ranges.size(); ++i) for (size_t k = i + 1; k < plan.ranges.size(); ++k)
            if (ranges_conflict(plan.ranges[i], plan.ranges[k])) errs.push_back("two patch lines of this package disagree at " + hex_u64(plan.ranges[i].start));
        if (!errs.empty()) {
            Result r = fail("E_MOD_CONFLICT", "conflicts with other mods or inside the package; nothing was changed");
            r.details = errs;
            return r;
        }
        Result r;
        r.ok = true;
        r.code = "OK";
        r.message = "valid";
        r.details = plan.warnings;
        return r;
    }

    bool entry_paths_sane(const std::string& id, const JEntry& e) const {
        std::string canon, why;
        if (!dest_allowed(e.dest, canon, why) || canon != e.dest) return false;
        if (e.backup.empty()) return !e.had_original;
        std::string pre = state_root_ + "/backups/" + id + "/";
        return e.backup.compare(0, pre.size(), pre) == 0 && e.backup.find("..") == std::string::npos && e.backup.find('/', pre.size()) == std::string::npos;
    }

    // Undo a journal, newest entry first. Keeps going after an error. Returns the errors; empty = fully restored
    // and the journal and backups are removed. Write-ahead: "restored" is persisted BEFORE the backup is deleted,
    // so an interrupted rollback can always be repeated (restoring twice is harmless, losing a backup is not).
    std::vector<std::string> rollback(Journal& j) {
        std::vector<std::string> errs;
        for (size_t k = j.entries.size(); k-- > 0;) {
            JEntry& e = j.entries[k];
            std::string cerr;
            bool restored = false;
            // The journal is a plain file under /data, so anyone who can write there could forge it. Never act on an entry
            // whose paths this manager could not have produced: the daemon's write whitelist applies to rollback too.
            if (!entry_paths_sane(j.id, e)) {
                errs.push_back("journal entry rejected (paths outside what this manager writes): " + e.dest);
                continue;
            }
            if (e.state == "writing" || e.state == "written") {
                if (e.had_original) {
                    if (!fs_.exists(e.backup)) errs.push_back("backup missing for " + e.dest + " (original lost)");
                    else if (!fs_.copy(e.backup, e.dest, cerr)) errs.push_back("restore of " + e.dest + " failed: " + cerr);
                    else restored = true;
                } else {
                    if (!fs_.remove(e.dest)) errs.push_back("could not remove " + e.dest);
                    else restored = true;
                }
            } else {
                restored = true;  // planned / backed_up / restored: the destination is not changed by this entry
            }
            if (!restored) {
                save(j);  // best effort: remember what is still pending
                continue;
            }
            if (e.state != "restored") {
                e.state = "restored";
                if (!save(j)) {
                    errs.push_back("journal write failed after restoring " + e.dest + " (backup kept)");
                    continue;
                }
            }
            if (!e.backup.empty() && fs_.exists(e.backup) && !fs_.remove(e.backup)) errs.push_back("could not remove backup " + e.backup);
        }
        if (errs.empty() && !fs_.remove(journal_path(j.id))) errs.push_back("could not remove the journal file");
        return errs;
    }
};

}  // namespace modpkg
}  // namespace ps5mod
