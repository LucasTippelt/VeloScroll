#include "daemon/daemon.h"

#include <vector>

namespace veloscroll {

void supervisor() {
    bool first_scan = true;
    while (!g.stop.isSet()) {
        maybeReloadConfig();
        std::set<std::string> matches;
        bool scan_ok = true;
        try {
            matches = findMatches();
        } catch (const std::exception& exc) {
            log(0, std::string("scan failed: ") + exc.what());
            matches.clear();
            scan_ok = false;
        }
        if (first_scan && matches.empty())
            log(1, "no matching device yet — waiting");
        first_scan = false;
        {
            std::lock_guard<std::mutex> lk(g.lock);
            std::vector<std::string> active_paths;
            for (const auto& kv : g.active) active_paths.push_back(kv.first);
            for (const auto& path : active_paths) {
                auto it = g.active.find(path);
                if (it == g.active.end()) continue;
                auto t = it->second;
                if (!t->isAlive()) {
                    g.active.erase(it);
                    g.release_ts.erase(path);
                } else if (scan_ok && !matches.count(path)) {
                    auto ev_stop = g.read_stop.find(path);
                    if (ev_stop != g.read_stop.end() && !ev_stop->second->isSet()) {
                        ev_stop->second->set();
                        g.release_ts[path] = monoNow();
                    } else {
                        auto rt = g.release_ts.find(path);
                        if (rt != g.release_ts.end() && monoNow() - rt->second > 10.0) {
                            auto d = g.devices.find(path);
                            if (d != g.devices.end()) {
                                try { d->second->close(); } catch (const std::exception&) {}
                            }
                        }
                    }
                    log(3, "device released (no longer selected): " + path);
                }
            }
            if (scan_ok) {
                for (const auto& path : matches) {
                    auto at = g.active.find(path);
                    if (at == g.active.end() || !at->second->isAlive()) {
                        g.active[path] = std::make_shared<ManagedThread>([path]() { run(path); });
                    }
                }
            }
        }
        g.stop.wait(g.supervisor_interval);
    }
}

} // namespace veloscroll
