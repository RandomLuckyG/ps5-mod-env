#include "mod_package.hpp"

#include <stdio.h>

#include <map>
#include <memory>
#include <stdexcept>

using namespace ps5mod;
using namespace ps5mod::modpkg;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_fails++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

struct Crash : std::runtime_error {
    Crash() : std::runtime_error("simulated crash") {}
};

// In-memory file system with one-shot fault injection on mutating operations.
struct FakeFs {
    std::map<std::string, std::string> files;
    int ops = 0;          // mutating operations performed so far
    int fail_at = -1;     // this operation number fails (returns false)
    int crash_at = -1;    // this operation number throws before doing anything
    int fail2_at = -1;    // second failing operation (for double faults)

    bool tick() {
        ++ops;
        if (ops == crash_at) throw Crash();
        return !(ops == fail_at || ops == fail2_at);
    }
    std::map<std::string, std::string> links;   // path prefix -> target (symlinks)
    FsOps make() {
        FsOps o;
        o.canon = [this](const std::string& p, std::string& out) {
            out = p;
            for (const auto& kv : links)
                if (p == kv.first || p.compare(0, kv.first.size() + 1, kv.first + "/") == 0) out = kv.second + p.substr(kv.first.size());
            return true;
        };
        o.exists = [this](const std::string& p) { return files.count(p) > 0; };
        o.read_text = [this](const std::string& p, std::string& out) {
            auto it = files.find(p);
            if (it == files.end() || it->second.size() > (1u << 20)) return false;
            out = it->second;
            return true;
        };
        o.write_text = [this](const std::string& p, const std::string& t) {
            if (!tick()) return false;
            files[p] = t;
            return true;
        };
        o.copy = [this](const std::string& s, const std::string& d, std::string& err) {
            if (!tick()) { err = "injected failure"; return false; }
            auto it = files.find(s);
            if (it == files.end()) { err = "no source"; return false; }
            files[d] = it->second;
            return true;
        };
        o.remove = [this](const std::string& p) {
            if (!tick()) return false;
            files.erase(p);
            return true;
        };
        o.list = [this](const std::string& dir, std::vector<std::string>& names) {
            names.clear();
            std::string pre = dir + "/";
            for (const auto& kv : files)
                if (kv.first.compare(0, pre.size(), pre) == 0 && kv.first.find('/', pre.size()) == std::string::npos) names.push_back(kv.first.substr(pre.size()));
            return true;
        };
        return o;
    }
};

static std::string manifest(const std::string& id, const std::string& extra = "", const std::string& version = "1.0.0") {
    return "{\"schema\":1,\"id\":\"" + id + "\",\"name\":\"N\",\"version\":\"" + version + "\",\"title_ids\":[\"PPSA01234\"]" + extra + "}";
}

static std::string xml_line(const std::string& app_ver, const std::string& addr, const std::string& hex) {
    return "<Patch><Metadata Name=\"p\" AppVer=\"" + app_ver + "\"><PatchList><Line Type=\"bytes\" Address=\"" + addr + "\" Value=\"" + hex +
           "\"/></PatchList></Metadata></Patch>";
}

static void add_pkg(FakeFs& fs, const std::string& id, const std::string& mj) {
    fs.files["/data/mods/" + id + "/mod.json"] = mj;
}

static std::string full_manifest(const std::string& id) {
    return manifest(id, ",\"game_versions\":[\"01.002.001\"],\"files\":[{\"src\":\"files/game.ini\",\"dest\":\"/data/user/cfg/game.ini\"},"
                        "{\"src\":\"files/new.bin\",\"dest\":\"/data/extra/new.bin\"}],"
                        "\"patches\":[{\"xml\":\"patches/p.xml\",\"title_id\":\"PPSA01234\"}],\"plugin\":\"plugin.sprx\"");
}

static void make_full_pkg(FakeFs& fs, const std::string& id) {
    add_pkg(fs, id, full_manifest(id));
    fs.files["/data/mods/" + id + "/files/game.ini"] = "NEW INI";
    fs.files["/data/mods/" + id + "/files/new.bin"] = "NEWBIN";
    fs.files["/data/mods/" + id + "/patches/p.xml"] = xml_line("01.002.001", "0x1000", "9090");
    fs.files["/data/mods/" + id + "/plugin.sprx"] = "ELF";
}

static void test_validators() {
    CHECK(valid_id("my-mod") && valid_id("a") && valid_id("a.b_c-1") && valid_id(std::string(48, 'a')));
    CHECK(!valid_id("") && !valid_id("-x") && !valid_id(".x") && !valid_id("A") && !valid_id("a b") && !valid_id("a/b") && !valid_id("a..b") &&
          !valid_id(std::string(49, 'a')));
    std::vector<uint32_t> v;
    CHECK(parse_version("1", v) && parse_version("01.002.001", v) && v.size() == 3 && v[1] == 2 && parse_version("1.2.3.4", v));
    CHECK(!parse_version("", v) && !parse_version("1.", v) && !parse_version(".1", v) && !parse_version("1.2.3.4.5", v) && !parse_version("a", v) &&
          !parse_version("1..2", v) && !parse_version("1234567890", v));
    CHECK(compare_version("1.2", "1.2.0") == 0 && compare_version("1.10", "1.9") > 0 && compare_version("01.002", "1.2") == 0 && compare_version("0.9", "1") < 0);
    CHECK(valid_title_id("PPSA01234") && valid_title_id("CUSA12345") && !valid_title_id("PPSA0123") && !valid_title_id("XXXX12345") && !valid_title_id("PPSA0123a"));
    CHECK(safe_rel("a") && safe_rel("a/b.bin") && safe_rel("files/x y.bin"));
    CHECK(!safe_rel("") && !safe_rel("/a") && !safe_rel("../a") && !safe_rel("a/../b") && !safe_rel("a//b") && !safe_rel("a/") && !safe_rel("./a") &&
          !safe_rel("a\\b") && !safe_rel("C:x") && !safe_rel(std::string("a\0b", 3)));
    std::string c, w;
    CHECK(dest_allowed("/data/user/x", c, w) && dest_allowed("/mnt/usb0/x", c, w) && dest_allowed("/data/a/../b", c, w) && c == "/data/b");
    CHECK(!dest_allowed("/system/x", c, w) && !dest_allowed("/data/ps5_mod_env/config.json", c, w) && !dest_allowed("/data/mods/other/x", c, w) &&
          !dest_allowed("/data/../system/x", c, w) && !dest_allowed("data/x", c, w) && !dest_allowed("/data2/x", c, w));
    CHECK(!dest_allowed("/data/ps5_mod_env", c, w));
}

static void test_manifest() {
    Manifest m;
    std::vector<std::string> e;
    CHECK(parse_manifest(full_manifest("x"), m, e) && e.empty() && m.files.size() == 2 && m.patches.size() == 1 && m.plugin == "plugin.sprx");
    CHECK(!parse_manifest("", m, e) && !parse_manifest("[]", m, e) && !parse_manifest("{", m, e));
    CHECK(!parse_manifest(manifest("x"), m, e));  // nothing in it
    CHECK(!parse_manifest("{\"schema\":2,\"id\":\"x\",\"version\":\"1\",\"title_ids\":[\"PPSA01234\"],\"plugin\":\"a\"}", m, e));
    CHECK(!parse_manifest(manifest("X", ",\"plugin\":\"a\""), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"plugin\":\"../a\""), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"plugin\":\"a\"", "1.x"), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"files\":[{\"src\":\"a\",\"dest\":\"/system/a\"}]"), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"files\":[{\"src\":\"/etc/a\",\"dest\":\"/data/a\"}]"), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"patches\":[{\"xml\":\"a.txt\",\"title_id\":\"PPSA01234\"}]"), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"patches\":[{\"xml\":\"a.xml\",\"title_id\":\"PPSA99999\"}]"), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"plugin\":\"a\",\"dependencies\":[{\"id\":\"x\"}]"), m, e));
    CHECK(!parse_manifest(manifest("x", ",\"plugin\":\"a\",\"vfs\":[{\"from\":\"../a\",\"to\":\"/data/a\"}]"), m, e));
    CHECK(parse_manifest(manifest("x", ",\"vfs\":[{\"from\":\"/app0/a.pak\",\"to\":\"/data/mods/x/a.pak\"}]"), m, e));
    CHECK(!parse_manifest(std::string(300 * 1024, ' '), m, e));
    CHECK(!parse_manifest("{\"schema\":1,\"id\":\"x\",\"version\":\"1\",\"title_ids\":[]}", m, e));
}

static void test_journal_roundtrip() {
    Journal j;
    j.id = "x"; j.version = "1.2"; j.state = "enabled";
    JEntry a; a.dest = "/data/a\"q"; a.backup = "/data/ps5_mod_env/mods/backups/x/0"; a.state = "written"; a.had_original = true;
    j.entries.push_back(a);
    Range r; r.title_id = "PPSA01234"; r.app_ver = "01.00"; r.start = 0x45ec831; r.bytes_hex = "9090";
    j.ranges.push_back(r);
    j.vfs.push_back("/app0/x"); j.vfs_to.push_back("/data/mods/x/x"); j.titles.push_back("PPSA01234"); j.deps.push_back("lib");
    Journal k;
    CHECK(journal_from_json(journal_to_json(j), k));
    CHECK(k.id == "x" && k.version == "1.2" && k.state == "enabled" && k.entries.size() == 1 && k.entries[0].dest == "/data/a\"q" && k.entries[0].had_original &&
          k.entries[0].state == "written" && k.ranges.size() == 1 && k.ranges[0].start == 0x45ec831 && k.ranges[0].bytes_hex == "9090" && k.vfs[0] == "/app0/x" &&
          k.vfs_to[0] == "/data/mods/x/x" && k.titles[0] == "PPSA01234" && k.deps[0] == "lib");
    // a journal from before vfs_to existed loads, and contributes no redirects
    Journal old;
    CHECK(journal_from_json("{\"id\":\"o\",\"version\":\"1\",\"state\":\"enabled\",\"vfs\":[\"/app0/y\"],\"deps\":[]}", old));
    CHECK(old.vfs_to.empty() && enabled_vfs_for_title({old}, "PPSA01234").empty());
    CHECK(!journal_from_json("nope", k) && !journal_from_json("{\"id\":\"BAD ID\"}", k));
}

static void test_ranges() {
    Range a{"PPSA01234", "1", "9090", 0x1000}, b{"PPSA01234", "1", "9090", 0x1001}, c{"PPSA01234", "1", "AAAA", 0x1001}, d{"PPSA01234", "2", "AAAA", 0x1001},
        e{"PPSA01234", "1", "AA", 0x1002};
    CHECK(!ranges_conflict(a, b));  // overlap, same bytes
    CHECK(ranges_conflict(a, c));   // overlap, different bytes
    CHECK(!ranges_conflict(a, d));  // other game version
    CHECK(!ranges_conflict(a, e));  // adjacent, no overlap
    std::vector<Range> out;
    collect_ranges("<Patch><Metadata Name=\"a\" AppVer=\"1\" ImageBase=\"0x500000\"><PatchList><Line Type=\"bytes\" Address=\"0x500010\" Value=\"9090\"/>"
                   "<Line Type=\"mask\" Address=\"48 8B\" Value=\"90\"/><Line Type=\"byte\" Address=\"0x500020\" Value=\"1\"/></PatchList></Metadata></Patch>",
                   "PPSA01234", out);
    CHECK(out.size() == 2 && out[0].start == 0x400010 && out[0].bytes_hex == "9090" && out[1].bytes_hex == "01");
    out.clear();
    collect_ranges("garbage <Line", "PPSA01234", out);
    CHECK(out.empty());
}

static void test_install_cycle_and_conflicts() {
    FakeFs fs;
    fs.files["/data/user/cfg/game.ini"] = "ORIGINAL INI";
    make_full_pkg(fs, "alpha");
    ModManager mm(fs.make());
    InstallOptions o;
    o.app_ver = "01.002.001";
    auto snapshot = fs.files;

    CHECK(mm.validate("alpha", o).ok);
    CHECK(fs.files == snapshot);  // validate changes nothing

    Result r = mm.install("alpha", o);
    CHECK(r.ok);
    CHECK(fs.files["/data/user/cfg/game.ini"] == "NEW INI" && fs.files["/data/extra/new.bin"] == "NEWBIN");
    CHECK(fs.files.count("/data/user/patches/xml_prospero/PPSA01234__alpha__p.xml") == 1);
    CHECK(fs.files["/data/ps5_mod_env/mods/backups/alpha/0"] == "ORIGINAL INI");
    CHECK(!mm.install("alpha", o).ok && mm.install("alpha", o).code == "E_MOD_ENABLED");

    // second mod: same destination and conflicting patch bytes
    add_pkg(fs, "beta", manifest("beta", ",\"files\":[{\"src\":\"f\",\"dest\":\"/data/extra/new.bin\"}]"));
    fs.files["/data/mods/beta/f"] = "X";
    r = mm.install("beta", o);
    CHECK(!r.ok && r.code == "E_MOD_CONFLICT" && !r.details.empty());
    add_pkg(fs, "gamma", manifest("gamma", ",\"patches\":[{\"xml\":\"p.xml\",\"title_id\":\"PPSA01234\"}]"));
    fs.files["/data/mods/gamma/p.xml"] = xml_line("01.002.001", "0x1001", "FFFF");
    r = mm.install("gamma", o);
    CHECK(!r.ok && r.code == "E_MOD_CONFLICT");
    fs.files["/data/mods/gamma/p.xml"] = xml_line("01.002.001", "0x1001", "9090");   // overlapping but identical bytes at 0x1001: fine? 0x1000..1002 vs 0x1001..1003
    // alpha wrote 90 90 at 0x1000-0x1001; gamma writes 90 90 at 0x1001-0x1002: byte 0x1001 is 90 in both -> no conflict
    CHECK(mm.install("gamma", o).ok);
    // vfs conflict
    add_pkg(fs, "vfs1", manifest("vfs1", ",\"vfs\":[{\"from\":\"/app0/a.pak\",\"to\":\"/data/mods/vfs1/a.pak\"}]"));
    add_pkg(fs, "vfs2", manifest("vfs2", ",\"vfs\":[{\"from\":\"/app0/a.pak\",\"to\":\"/data/mods/vfs2/a.pak\"}]"));
    r = mm.install("vfs1", o);
    CHECK(r.ok);
    bool vfs_note = false;
    for (const auto& d : r.details) if (d.find("vfs_apply") != std::string::npos) vfs_note = true;
    CHECK(vfs_note);
    CHECK(mm.install("vfs2", o).code == "E_MOD_CONFLICT");
    {   // the enabled mod's redirect is what the daemon would apply, for its own title only
        auto pairs = enabled_vfs_for_title(mm.all_journals(), "PPSA01234");
        CHECK(pairs.size() == 1 && pairs[0].first == "/app0/a.pak" && pairs[0].second == "/data/mods/vfs1/a.pak");
        CHECK(enabled_vfs_for_title(mm.all_journals(), "PPSA09999").empty());
        CHECK(mm.disable("vfs1").ok);
        CHECK(enabled_vfs_for_title(mm.all_journals(), "PPSA01234").empty());   // disabled mod: no redirect left
        CHECK(mm.install("vfs1", o).ok);
    }

    // version gate
    InstallOptions wrong;
    wrong.app_ver = "01.003.000";
    FakeFs f2;
    make_full_pkg(f2, "alpha");
    ModManager m2(f2.make());
    CHECK(m2.install("alpha", wrong).code == "E_MOD_VERSION");
    wrong.force = true;
    CHECK(m2.install("alpha", wrong).ok);
    CHECK(m2.disable("alpha").ok);
    InstallOptions unknown;  // unknown game version only warns
    CHECK(m2.install("alpha", unknown).ok);
    CHECK(m2.disable("alpha").ok);

    // disable restores the original state completely
    CHECK(mm.disable("vfs1").ok && mm.disable("gamma").ok && mm.disable("alpha").ok);
    CHECK(fs.files["/data/user/cfg/game.ini"] == "ORIGINAL INI");
    CHECK(fs.files.count("/data/extra/new.bin") == 0);
    CHECK(fs.files.count("/data/user/patches/xml_prospero/PPSA01234__alpha__p.xml") == 0);
    // only the (untouched) packages and the original remain
    for (const auto& kv : fs.files) CHECK(kv.first.compare(0, 11, "/data/mods/") == 0 || kv.first == "/data/user/cfg/game.ini");
    CHECK(mm.disable("alpha").code == "E_MOD_NOT_ENABLED");
}

static void test_dependencies() {
    FakeFs fs;
    add_pkg(fs, "lib", manifest("lib", ",\"files\":[{\"src\":\"f\",\"dest\":\"/data/lib.bin\"}]", "1.5"));
    fs.files["/data/mods/lib/f"] = "L";
    add_pkg(fs, "app", manifest("app", ",\"files\":[{\"src\":\"f\",\"dest\":\"/data/app.bin\"}],\"dependencies\":[{\"id\":\"lib\",\"min_version\":\"1.2\"}]"));
    fs.files["/data/mods/app/f"] = "A";
    add_pkg(fs, "app2", manifest("app2", ",\"files\":[{\"src\":\"f\",\"dest\":\"/data/app2.bin\"}],\"dependencies\":[{\"id\":\"lib\",\"min_version\":\"2.0\"}]"));
    fs.files["/data/mods/app2/f"] = "A";
    ModManager mm(fs.make());
    CHECK(mm.install("app").code == "E_MOD_DEPENDENCY");       // lib not enabled
    CHECK(mm.install("lib").ok);
    CHECK(mm.install("app2").code == "E_MOD_DEPENDENCY");      // too old
    CHECK(mm.install("app").ok);
    Result r = mm.disable("lib");
    CHECK(!r.ok && r.code == "E_MOD_DEPENDENTS" && r.details.size() == 1 && r.details[0] == "app");
    CHECK(fs.files.count("/data/lib.bin") == 1);                // still in place
    CHECK(mm.disable("app").ok && mm.disable("lib").ok);
}

static std::map<std::string, std::string> setup(FakeFs& fs) {
    fs.files["/data/user/cfg/game.ini"] = "ORIGINAL INI";
    fs.files["/data/extra/unrelated.txt"] = "keep me";
    make_full_pkg(fs, "alpha");
    return fs.files;
}

// A failure of any single operation during install must leave the file system exactly as it was.
static void test_fault_injection_every_operation() {
    int total_ops = 0;
    {
        FakeFs fs;
        setup(fs);
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        CHECK(mm.install("alpha", o).ok);
        total_ops = fs.ops;
    }
    CHECK(total_ops > 10);
    for (int k = 1; k <= total_ops; ++k) {
        FakeFs fs;
        auto before = setup(fs);
        fs.fail_at = k;
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        Result r = mm.install("alpha", o);
        CHECK(!r.ok);
        if (fs.files != before) {
            fprintf(stderr, "state differs after failure at op %d (%s)\n", k, r.message.c_str());
            for (const auto& kv : fs.files) if (!before.count(kv.first)) fprintf(stderr, "  extra: %s\n", kv.first.c_str());
        }
        CHECK(fs.files == before);
    }
}

// A crash (process killed) at any operation is repaired by recover().
static void test_crash_at_every_operation() {
    int total_ops = 0;
    {
        FakeFs fs;
        setup(fs);
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        mm.install("alpha", o);
        total_ops = fs.ops;
    }
    for (int k = 1; k <= total_ops; ++k) {
        FakeFs fs;
        auto before = setup(fs);
        fs.crash_at = k;
        {
            ModManager mm(fs.make());
            InstallOptions o;
            o.app_ver = "01.002.001";
            bool crashed = false;
            try { mm.install("alpha", o); } catch (const Crash&) { crashed = true; }
            CHECK(crashed);
        }
        fs.crash_at = -1;
        ModManager after_restart(fs.make());
        InstallOptions o2;
        o2.app_ver = "01.002.001";
        bool had_journal = fs.files.count("/data/ps5_mod_env/mods/journal/alpha.json") > 0;
        Result inst = after_restart.install("alpha", o2);   // refused while the interrupted journal exists
        if (had_journal) CHECK(!inst.ok && inst.code == "E_MOD_INTERRUPTED");
        if (inst.ok) after_restart.disable("alpha");
        Result rec = after_restart.recover();
        CHECK(rec.ok);
        if (fs.files != before) {
            fprintf(stderr, "state differs after crash at op %d\n", k);
            for (const auto& kv : fs.files) if (!before.count(kv.first)) fprintf(stderr, "  extra: %s\n", kv.first.c_str());
        }
        CHECK(fs.files == before);
    }
}

// A second failure during rollback is reported, keeps the journal, and a later recover() finishes the job.
static void test_double_fault_then_recover() {
    int total_ops = 0;
    {
        FakeFs fs;
        setup(fs);
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        mm.install("alpha", o);
        total_ops = fs.ops;
    }
    int incomplete = 0;
    for (int k = 3; k < total_ops; ++k) {
        for (int k2 = k + 1; k2 <= total_ops + 4; k2 += 3) {
            FakeFs fs;
            auto before = setup(fs);
            fs.fail_at = k;
            fs.fail2_at = k2;
            ModManager mm(fs.make());
            InstallOptions o;
            o.app_ver = "01.002.001";
            Result r = mm.install("alpha", o);
            CHECK(!r.ok);
            fs.fail_at = fs.fail2_at = -1;
            if (r.code == "E_MOD_INSTALL_FAILED" && r.message.find("INCOMPLETE") != std::string::npos) ++incomplete;
            ModManager again(fs.make());
            Result rec = again.recover();
            CHECK(rec.ok);
            if (fs.files != before || !rec.ok) {
                fprintf(stderr, "double fault k=%d k2=%d: %s | %s\n", k, k2, r.message.c_str(), rec.message.c_str());
                for (const auto& d : rec.details) fprintf(stderr, "   rec: %s\n", d.c_str());
                for (const auto& kv : fs.files) if (!before.count(kv.first)) fprintf(stderr, "   extra: %s\n", kv.first.c_str());
                for (const auto& kv : before) if (!fs.files.count(kv.first) || fs.files[kv.first] != kv.second) fprintf(stderr, "   changed/missing: %s\n", kv.first.c_str());
            }
            CHECK(fs.files == before);
        }
    }
    CHECK(incomplete > 0);  // the sweep really exercised incomplete rollbacks
}

// Crash while recover() itself is running (twice in a row): the next recover() still restores everything.
static void test_crash_during_recovery() {
    for (int install_crash = 4; install_crash <= 14; install_crash += 2) {
        for (int rec_crash = 1; rec_crash <= 14; ++rec_crash) {
            FakeFs fs;
            auto before = setup(fs);
            fs.crash_at = install_crash;
            try {
                ModManager mm(fs.make());
                InstallOptions o;
                o.app_ver = "01.002.001";
                mm.install("alpha", o);
            } catch (const Crash&) {}
            fs.crash_at = fs.ops + rec_crash;
            try {
                ModManager mm(fs.make());
                mm.recover();
            } catch (const Crash&) {}
            fs.crash_at = -1;
            ModManager again(fs.make());
            CHECK(again.recover().ok);
            CHECK(fs.files == before);
        }
    }
}

// Regression: a crash in the middle of disable() must not leave a mod that still claims to be enabled.
static void test_crash_during_disable() {
    int total = 0;
    {
        FakeFs fs;
        setup(fs);
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        CHECK(mm.install("alpha", o).ok);
        int base = fs.ops;
        CHECK(mm.disable("alpha").ok);
        total = fs.ops - base;
    }
    CHECK(total > 5);
    for (int k = 1; k <= total; ++k) {
        FakeFs fs;
        auto before = setup(fs);
        {
            ModManager mm(fs.make());
            InstallOptions o;
            o.app_ver = "01.002.001";
            CHECK(mm.install("alpha", o).ok);
            fs.crash_at = fs.ops + k;
            try { mm.disable("alpha"); } catch (const Crash&) {}
            fs.crash_at = -1;
        }
        ModManager again(fs.make());
        CHECK(again.recover().ok);
        Journal jj;
        if (again.load_journal("alpha", jj)) {   // the crash came before anything was undone: still fully enabled
            CHECK(jj.state == "enabled" && fs.files["/data/user/cfg/game.ini"] == "NEW INI");
            CHECK(again.disable("alpha").ok);
        }
        if (fs.files != before) {
            fprintf(stderr, "disable crashed at op %d: state differs after recover\n", k);
            for (const auto& kv : fs.files) if (!before.count(kv.first)) fprintf(stderr, "  extra: %s\n", kv.first.c_str());
            for (const auto& kv : before) if (!fs.files.count(kv.first) || fs.files[kv.first] != kv.second) fprintf(stderr, "  changed/missing: %s\n", kv.first.c_str());
        }
        CHECK(fs.files == before);
    }
}

// A forged journal (it is an ordinary file under /data) must not make rollback delete or overwrite paths outside the whitelist.
static void test_forged_journal_is_not_obeyed() {
    const char* bad_dests[] = {"/system/important.bin", "/data/ps5_mod_env/config.json", "/data/mods/other/mod.json", "/etc/passwd", "/data/../system/x"};
    for (const char* bad : bad_dests) {
        FakeFs fs;
        fs.files[bad] = "PRECIOUS";
        fs.files["/data/ps5_mod_env/mods/backups/evil/0"] = "ATTACKER";
        Journal j;
        j.id = "evil"; j.version = "1"; j.state = "enabled";
        JEntry e; e.dest = bad; e.state = "written"; e.had_original = false;
        j.entries.push_back(e);
        JEntry e2; e2.dest = bad; e2.state = "written"; e2.had_original = true; e2.backup = "/data/ps5_mod_env/mods/backups/evil/0";
        j.entries.push_back(e2);
        fs.files["/data/ps5_mod_env/mods/journal/evil.json"] = journal_to_json(j);
        ModManager mm(fs.make());
        Result r = mm.disable("evil");
        CHECK(!r.ok && r.code == "E_MOD_ROLLBACK_INCOMPLETE");
        CHECK(fs.files[bad] == "PRECIOUS");                     // neither removed nor overwritten
    }
    // backup path pointing somewhere else is refused too
    FakeFs fs;
    fs.files["/data/target"] = "T";
    fs.files["/data/secret"] = "S";
    Journal j;
    j.id = "evil"; j.state = "enabled";
    JEntry e; e.dest = "/data/target"; e.state = "written"; e.had_original = true; e.backup = "/data/secret";
    j.entries.push_back(e);
    fs.files["/data/ps5_mod_env/mods/journal/evil.json"] = journal_to_json(j);
    ModManager mm(fs.make());
    CHECK(!mm.disable("evil").ok);
    CHECK(fs.files["/data/target"] == "T" && fs.files["/data/secret"] == "S");
}

// Symlinks must not lead a package out of its folder or a destination out of the whitelist.
static void test_symlinks_are_resolved() {
    {   // destination directory is a symlink into the system partition
        FakeFs fs;
        make_full_pkg(fs, "alpha");
        fs.links["/data/user/cfg"] = "/system/priv";
        auto before = fs.files;
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        Result r = mm.install("alpha", o);
        CHECK(!r.ok && r.code == "E_MOD_INVALID");
        CHECK(fs.files == before);                       // nothing written, no journal left
    }
    {   // a package file is a symlink to the daemon's config (PIN)
        FakeFs fs;
        make_full_pkg(fs, "alpha");
        fs.files["/data/ps5_mod_env/config.json"] = "PIN";
        fs.links["/data/mods/alpha/files/new.bin"] = "/data/ps5_mod_env/config.json";
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        CHECK(mm.install("alpha", o).code == "E_MOD_INVALID");
        CHECK(fs.files.count("/data/extra/new.bin") == 0);
    }
    {   // harmless link inside the package is fine
        FakeFs fs;
        make_full_pkg(fs, "alpha");
        fs.links["/data/mods/alpha/files"] = "/data/mods/alpha/real_files";
        fs.files["/data/mods/alpha/real_files/game.ini"] = "NEW INI";
        fs.files["/data/mods/alpha/real_files/new.bin"] = "NEWBIN";
        ModManager mm(fs.make());
        InstallOptions o;
        o.app_ver = "01.002.001";
        CHECK(mm.install("alpha", o).ok);
    }
}

static void test_missing_pieces() {
    FakeFs fs;
    ModManager mm(fs.make());
    CHECK(mm.install("nope").code == "E_MOD_INVALID");
    CHECK(mm.install("Bad Id").code == "E_MOD_INVALID");
    add_pkg(fs, "m", manifest("m", ",\"files\":[{\"src\":\"missing\",\"dest\":\"/data/a\"}]"));
    Result r = mm.install("m");
    CHECK(r.code == "E_MOD_INVALID" && fs.files.count("/data/ps5_mod_env/mods/journal/m.json") == 0);
    add_pkg(fs, "n", manifest("other-name", ",\"plugin\":\"p\""));   // id does not match the folder
    CHECK(mm.install("n").code == "E_MOD_INVALID");
    add_pkg(fs, "d", manifest("d", ",\"files\":[{\"src\":\"a\",\"dest\":\"/data/a\"},{\"src\":\"b\",\"dest\":\"/data/a\"}]"));
    fs.files["/data/mods/d/a"] = "1";
    fs.files["/data/mods/d/b"] = "2";
    CHECK(mm.install("d").code == "E_MOD_INVALID");                  // two entries, one destination
    CHECK(mm.recover().ok && mm.recover().message == "nothing to recover");
}

// Random damage to a valid manifest must never crash the parser (ASan/UBSan run this).
static void test_manifest_fuzz() {
    std::string base = full_manifest("fuzz");
    uint32_t seed = 12345;
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (int it = 0; it < 4000; ++it) {
        std::string s = base;
        int n = 1 + static_cast<int>(rnd() % 4);
        for (int k = 0; k < n; ++k) {
            size_t p = rnd() % s.size();
            switch (rnd() % 4) {
                case 0: s[p] = static_cast<char>(rnd()); break;
                case 1: s.erase(p, 1 + rnd() % 8); break;
                case 2: s.insert(p, 1, "{}[]\":,\\"[rnd() % 8]); break;
                default: s.resize(p); break;
            }
            if (s.empty()) break;
        }
        Manifest m;
        std::vector<std::string> e;
        bool ok = parse_manifest(s, m, e);
        if (ok) {  // whatever parses must satisfy the invariants
            CHECK(valid_id(m.id));
            for (const auto& f : m.files) { std::string c, w; CHECK(dest_allowed(f.dest, c, w)); CHECK(safe_rel(f.src)); }
        }
    }
}

int main() {
    test_validators();
    test_manifest();
    test_journal_roundtrip();
    test_ranges();
    test_install_cycle_and_conflicts();
    test_dependencies();
    test_missing_pieces();
    test_fault_injection_every_operation();
    test_crash_at_every_operation();
    test_double_fault_then_recover();
    test_crash_during_recovery();
    test_crash_during_disable();
    test_forged_journal_is_not_obeyed();
    test_symlinks_are_resolved();
    test_manifest_fuzz();
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
