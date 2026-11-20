#include "backup.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace veloscroll {

namespace {
std::string timestamp(bool microseconds) {
    auto now = std::chrono::system_clock::now();
    auto tt = std::chrono::system_clock::to_time_t(now);
    std::tm lt{};
    localtime_r(&tt, &lt);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &lt);
    std::string s = buf;
    if (microseconds) {
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count() % 1000000;
        char mb[8];
        std::snprintf(mb, sizeof(mb), "%06lld", static_cast<long long>(us));
        s += mb;
    }
    return s;
}

void copyFile(const fs::path& src, const fs::path& dst) {
    std::ifstream in(src, std::ios::binary);
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
    // best-effort mtime preservation (shutil.copy2 semantics)
    auto ftime = fs::last_write_time(src);
    std::error_code ec;
    fs::last_write_time(dst, ftime, ec);
}
} // namespace

std::string createBackup(const std::string& path, bool microseconds) {
    std::string bak = path + ".bak-" + timestamp(microseconds);
    copyFile(path, bak);
    return bak;
}

std::vector<std::string> pruneBackups(const std::string& path, int maxBackups) {
    if (maxBackups < -1) {
        throw OpError("invalid MAX_BACKUPS " + std::to_string(maxBackups) +
                      " — use -1 (unlimited), 0 (backups disabled), or a positive number of backups to keep");
    }
    if (maxBackups <= 0) return {};
    fs::path p(path);
    std::string prefix = p.filename().string() + ".bak-";
    std::vector<fs::path> candidates;
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(p.parent_path(), ec)) {
        if (entry.path().filename().string().rfind(prefix, 0) == 0)
            candidates.push_back(entry.path());
    }
    std::sort(candidates.begin(), candidates.end());
    std::vector<std::string> pruned;
    int excess = static_cast<int>(candidates.size()) - maxBackups;
    for (int i = 0; i < excess; ++i) {
        std::error_code rmec;
        fs::remove(candidates[i], rmec);
        if (rmec)
            throw OpError("could not delete old backup " + candidates[i].string() + ": " + rmec.message());
        pruned.push_back(candidates[i].filename().string());
    }
    return pruned;
}

std::string prunedNote(const std::vector<std::string>& pruned, int maxBackups) {
    std::string s;
    for (size_t i = 0; i < pruned.size(); ++i) {
        if (i) s += ", ";
        s += pruned[i];
    }
    s += " — deleted because MAX_BACKUPS=" + std::to_string(maxBackups) +
         " keeps only the newest " + std::to_string(maxBackups) + " backup(s)";
    return s;
}

} // namespace veloscroll
