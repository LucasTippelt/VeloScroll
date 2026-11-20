#include "tuning/tuning.h"

#include <sys/stat.h>

#include <iostream>

namespace veloscroll::tuning {

namespace {
int64_t mtimeNs(const struct stat& st) {
    return (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
}
}  // namespace

// One reload check mirroring veloscroll._maybe_reload_config — but printed unconditionally, since
// this is a terminal tool.
void maybeReload() {
    struct stat st;
    if (stat(g.CONFIG_PATH.c_str(), &st) != 0) {
        if (g.cfg_stat.has_value()) {  // was present, now gone — say so once
            line("config file missing — keeping current values");
            g.cfg_stat.reset();
        }
        return;
    }
    auto cur = std::make_pair(mtimeNs(st), (int64_t)st.st_size);
    if (g.cfg_stat.has_value() && g.cfg_stat.value() == cur) return;
    g.cfg_stat = cur;  // update before parsing: a rejected parse is not retried until the file changes again
    std::map<std::string, Value> values;
    try {
        values = loadConfig();
    } catch (const ConfigError& exc) {
        line(std::string("config reload rejected, keeping current values: ") + exc.what());
        return;
    }
    std::vector<std::string> errors = checkConfig(values);
    if (!errors.empty()) {
        std::string joined;
        for (size_t i = 0; i < errors.size(); ++i) {
            if (i) joined += "; ";
            joined += errors[i];
        }
        line("config reload rejected, keeping current values: " + joined);
        return;
    }
    auto changed = applyValues(values);  // takes g.lock internally; in-progress holds keep their
                                         // accumulators while thresholds/counts switch immediately
    bool disabledChanged = false;
    for (const auto& tup : changed)
        if (std::get<0>(tup) == "DISABLED_BTN") disabledChanged = true;
    if (disabledChanged && bypass) {  // rebind/none mid-latch un-sticks the latch
        bypass = false;
        line("[bypass] latch cleared by button-key change");
    }
    if (!changed.empty()) {
        std::string s;
        for (size_t i = 0; i < changed.size(); ++i) {
            if (i) s += ", ";
            s += std::get<0>(changed[i]) + " " + repr(std::get<1>(changed[i])) + "->" +
                 repr(std::get<2>(changed[i]));
        }
        line("config reloaded: " + s);
    }
}

// 1 s hot-reload loop; exits on the shared stop event.
void reloadPoller(StopEvent* stop) {
    while (!stop->isSet()) {
        if (stop->wait(1.0)) return;
        maybeReload();
    }
}

// Rescan every 2 s like the supervisor until a match appears; nullopt if stopped first.
std::optional<std::vector<std::string>> waitForMatches(StopEvent* stop) {
    bool announced = false;
    while (!stop->isSet()) {
        std::set<std::string> matches;
        try {
            matches = findMatches();
        } catch (const std::exception& exc) {
            std::cout << "scan failed: " << exc.what() << "\n";  // same wording as the daemon's supervisor
            std::cout.flush();
            matches.clear();
        }
        if (!matches.empty()) return std::vector<std::string>(matches.begin(), matches.end());
        if (!announced) {  // like the supervisor's first-scan line, said once per waiting episode
            std::cout << "no matching device yet — waiting\n";
            std::cout.flush();
            announced = true;
        }
        stop->wait(2.0);
    }
    return std::nullopt;
}

}  // namespace veloscroll::tuning
