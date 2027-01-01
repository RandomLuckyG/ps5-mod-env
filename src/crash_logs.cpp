#include "crash_logs.hpp"
#include "file_follow.hpp"
#include "log_hub.hpp"

#include <dirent.h>

namespace ps5mod {

static const char* kDir = "/data/ps5_mod_env/crashes/logs";
static const char* kListFile = "/data/ps5_mod_env/crash_logs.json";

static std::vector<std::string> names_in(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n != "." && n != "..") out.push_back(n);
        }
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

static bool write_file(const std::string& path, const std::string& data) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = write(fd, data.data() + done, data.size() - done);
        if (n <= 0) break;
        done += static_cast<size_t>(n);
    }
    close(fd);
    return done == data.size();
}

CrashLogs& CrashLogs::instance() {
    static CrashLogs inst;
    return inst;
}

void CrashLogs::load() {
    if (loaded_) return;
    loaded_ = true;
    std::string text;
    JsonVal v;
    if (!read_at(kListFile, 0, 256 * 1024, text) || !parse_json(text, v) || v.type != JsonVal::Object) return;
    for (const auto& t : v.oval) {
        if (t.second.type != JsonVal::Array || !good_title(t.first)) continue;
        for (const auto& p : t.second.aval)
            if (p.type == JsonVal::String && files_[t.first].size() < kMaxFiles) files_[t.first].push_back(p.sval);
    }
}

static std::string list_json(const std::map<std::string, std::vector<std::string>>& files) {
    std::string j = "{";
    for (const auto& t : files) {
        j += std::string(j.size() > 1 ? "," : "") + json_str(t.first) + ":[";
        for (size_t i = 0; i < t.second.size(); ++i) j += (i ? "," : "") + json_str(t.second[i]);
        j += "]";
    }
    return j + "}";
}

bool CrashLogs::store() { return write_file(kListFile, list_json(files_)); }

bool CrashLogs::set(const std::string& title, const std::vector<std::string>& paths, std::string& err) {
    MutexGuard g(&mu_);
    load();
    if (!good_title(title)) { err = "title_id: letters and digits only"; return false; }
    if (paths.size() > kMaxFiles) { err = "at most " + std::to_string(kMaxFiles) + " files for a title"; return false; }
    if (!files_.count(title) && files_.size() >= kMaxTitles) { err = "at most " + std::to_string(kMaxTitles) + " titles"; return false; }
    if (paths.empty()) files_.erase(title);
    else files_[title] = paths;
    if (!store()) { err = std::string("could not write ") + kListFile; return false; }
    return true;
}

std::vector<std::string> CrashLogs::files_of(const std::string& title) const {
    std::vector<std::string> out;
    for (const std::string& key : {title, std::string()}) {
        const auto it = files_.find(key);
        if (it == files_.end()) continue;
        for (const auto& p : it->second) if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    }
    return out;
}

std::string CrashLogs::save(const std::string& title, long pid, const std::string& reason) {
    MutexGuard g(&mu_);
    load();
    const bool same_run = pid > 0 && pid == last_pid_ && !last_dir_.empty();
    std::string dir = same_run ? last_dir_ : "";
    for (const std::string& path : files_of(title)) {
        struct stat st{};
        if (!is_regular_file(path, st) || st.st_size == 0) continue;
        const std::string now = std::to_string(st.st_size) + ":" + std::to_string(static_cast<long long>(st.st_mtime));
        if (seen_[path] == now) continue;
        const uint64_t size = static_cast<uint64_t>(st.st_size);
        std::string data;
        if (!read_at(path, size > kMaxBytes ? size - kMaxBytes : 0, static_cast<size_t>(std::min(size, kMaxBytes)), data)) continue;
        if (dir.empty()) {
            mkdir("/data/ps5_mod_env/crashes", 0755);
            mkdir(kDir, 0755);
            dir = std::string(kDir) + "/" + std::to_string(unix_ms()) + "_" + (title.empty() || !good_title(title) ? "unknown" : title) + "_" + reason;
            mkdir(dir.c_str(), 0755);
        }
        if (write_file(dir + "/" + flat_name(path), data)) seen_[path] = now;
    }
    if (dir.empty()) return "";
    if (pid > 0) { last_pid_ = pid; last_dir_ = dir; }
    if (!same_run) LogHub::instance().push("daemon", "INFO", "Saved the registered log files in " + dir);
    std::vector<std::string> sets;
    for (const auto& n : names_in(kDir)) if (is_set_name(n)) sets.push_back(n);
    for (size_t i = 0; i + kKeepSets < sets.size(); ++i) {
        const std::string old = std::string(kDir) + "/" + sets[i];
        for (const auto& f : names_in(old)) unlink((old + "/" + f).c_str());
        rmdir(old.c_str());
    }
    return dir;
}

std::string CrashLogs::json() {
    MutexGuard g(&mu_);
    load();
    std::string sets = "[";
    for (const auto& n : names_in(kDir)) {
        if (!is_set_name(n)) continue;
        sets += std::string(sets.size() > 1 ? "," : "") + "{\"dir\":" + json_str(std::string(kDir) + "/" + n) + ",\"files\":[";
        const auto files = names_in(std::string(kDir) + "/" + n);
        for (size_t i = 0; i < files.size(); ++i) sets += (i ? "," : "") + json_str(files[i]);
        sets += "]}";
    }
    return "{\"registered\":" + list_json(files_) + ",\"saved\":" + sets + "]}";
}

}  // namespace ps5mod
