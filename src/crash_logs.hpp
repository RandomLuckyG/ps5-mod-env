#pragma once

// Copies of a game's or plugin's own log files, taken when the game ends, because most of them are overwritten at the next
// start. A client registers the files once per title (POST /crash/logs); the daemon keeps the last sets under
// /data/ps5_mod_env/crashes/logs/<time>_<title>_<reason>/.

#include "common.hpp"

#include <map>

namespace ps5mod {

class CrashLogs {
public:
    static constexpr size_t kMaxFiles = 8;                      // per title
    static constexpr size_t kMaxTitles = 32;
    static constexpr uint64_t kMaxBytes = 2 * 1024 * 1024;      // the end of each file
    static constexpr size_t kKeepSets = 10;

    static CrashLogs& instance();

    // Replaces the list of a title ("" = every title); an empty list forgets it. paths are already checked for reading.
    bool set(const std::string& title, const std::vector<std::string>& paths, std::string& err);
    // Copies the files of this title. A second call for the same process writes into the same folder. Returns the folder,
    // or "" when there was nothing (new) to copy.
    std::string save(const std::string& title, long pid, const std::string& reason);
    std::string json();

    // Pure helpers (unit-tested)
    static std::string flat_name(const std::string& path);      // /data/my_mod/log.txt -> data_my_mod_log.txt
    static bool is_set_name(const std::string& name);           // only folders this class made are ever deleted
    static bool good_title(const std::string& title);

private:
    void load();
    bool store();
    std::vector<std::string> files_of(const std::string& title) const;

    pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
    bool loaded_ = false;
    std::map<std::string, std::vector<std::string>> files_;
    std::map<std::string, std::string> seen_;                   // path -> "size:mtime" of the last copy
    long last_pid_ = -1;
    std::string last_dir_;
};

inline std::string CrashLogs::flat_name(const std::string& path) {
    std::string out;
    for (char c : path) {
        const bool ok = isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_';
        if (ok) out.push_back(c);
        else if (!out.empty()) out.push_back('_');
    }
    return out.size() > 120 ? out.substr(out.size() - 120) : out;
}

inline bool CrashLogs::good_title(const std::string& t) {
    if (t.size() > 16) return false;
    for (char c : t) if (!isalnum(static_cast<unsigned char>(c))) return false;
    return true;
}

inline bool CrashLogs::is_set_name(const std::string& n) {
    const size_t a = n.find('_');
    return a == 13 && n.find_first_not_of("0123456789") == a && n.size() > a + 2 && n.find('/') == std::string::npos;
}

}  // namespace ps5mod
