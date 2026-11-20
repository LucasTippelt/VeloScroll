#include "seed/seed.h"
#include "seed/seed_internal.h"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

#include "backup.h"
#include "errors.h"

namespace fs = std::filesystem;

namespace veloscroll::seed {

// --- injectable seams (defined here; defaults = the production helpers) ---
std::function<std::vector<Candidate>()> scanDevicesFn{&scanDevices};
std::function<RealDevice(const Value&, const std::string&, const std::optional<std::string>&)> discoverFn{
    &discoverRealMouse};
std::function<std::string(const std::string&)> whichFn{&whichCmd};
std::function<BusctlResult(const std::vector<std::string>&)> runCmdFn{&runSubprocess};
std::function<std::optional<std::string>(const std::string&)> virtualNodeFn{&findVirtualNode};
std::function<int()> geteuidFn{[]() { return ::geteuid(); }};

void resetSeams() {
    scanDevicesFn = &scanDevices;
    discoverFn = &discoverRealMouse;
    whichFn = &whichCmd;
    runCmdFn = &runSubprocess;
    virtualNodeFn = &findVirtualNode;
    geteuidFn = []() { return ::geteuid(); };
}

namespace {

std::string hexId(int v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%x", v);
    return buf;
}

std::string realPath(const std::string& p) {
    char buf[4096];
    if (::realpath(p.c_str(), buf)) return buf;
    return p;  // fall back to the given path if it cannot be resolved
}

// Ambiguity tiebreak (KDE-specific; a no-op when kcminputrc does not exist): does the candidate
// already have its own per-device group?
bool hasKcminputGroup(const Candidate& d) {
    if (!d.usb.has_value()) return false;
    std::string path = kcminputrcPath();
    std::error_code ec;
    if (!fs::exists(path, ec)) return false;
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    IniFile cp;
    try {
        cp = IniParser::parse(ss.str());
    } catch (const ConfigError&) {
        return false;
    }
    std::string section = libinputSection(std::get<0>(*d.usb), std::get<1>(*d.usb), d.name);
    return cp.hasSection(section);
}

struct SeedArgs {
    std::optional<std::string> name;
    bool apply_only = false;
    bool remove_stale = false;
};

SeedArgs parseArgs(const std::vector<std::string>& args) {
    SeedArgs a;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--name") {
            if (i + 1 >= args.size()) throw UsageError("--name requires a value");
            a.name = args[++i];
        } else if (arg == "--apply-only") {
            a.apply_only = true;
        } else if (arg == "--remove-stale-config") {
            a.remove_stale = true;
        } else {
            throw UsageError("unrecognized arguments: " + arg);
        }
    }
    return a;
}

}  // namespace

std::string kcminputrcPath() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    std::string base;
    if (xdg && *xdg) {
        base = xdg;
    } else {
        const char* home = std::getenv("HOME");
        base = std::string(home ? home : "") + "/.config";
    }
    return detail::joinPath(base, "kcminputrc");
}

std::string libinputSection(int vendor, int product, const std::string& name) {
    return "Libinput][" + std::to_string(vendor) + "][" + std::to_string(product) + "][" + name;
}

bool selected(const Candidate& d, const Value& deviceMatch, const std::string& nameMatch,
              const std::optional<std::string>& nameOverride) {
    if (detail::containsIgnoreCase(d.name, "veloscroll")) return false;  // never the virtual device
    if (!d.rel) return false;
    if (nameOverride.has_value())
        return detail::containsIgnoreCase(d.name, *nameOverride);  // --name skips ID matching
    if (is_none(deviceMatch))
        return detail::containsIgnoreCase(d.name, nameMatch);
    if (is_str(deviceMatch))
        return realPath(d.node) == realPath(as_str(deviceMatch));
    if (!d.usb.has_value()) return false;
    auto [vendor, product] = as_pair(deviceMatch);
    return std::get<0>(*d.usb) == static_cast<int>(vendor) && std::get<1>(*d.usb) == static_cast<int>(product);
}

RealDevice discoverRealMouse(const Value& deviceMatch, const std::string& nameMatch,
                             const std::optional<std::string>& nameOverride) {
    std::vector<Candidate> candidates;
    for (const auto& d : scanDevicesFn())
        if (selected(d, deviceMatch, nameMatch, nameOverride)) candidates.push_back(d);
    if (candidates.empty())
        throw SeedError("no matching real mouse found — plug it in or pass --name <NAME> to select by device name");
    if (candidates.size() > 1) {
        std::vector<Candidate> withGroup;
        for (const auto& d : candidates)
            if (hasKcminputGroup(d)) withGroup.push_back(d);
        if (withGroup.size() == 1) {
            candidates = std::move(withGroup);
        } else {
            std::string listing;
            for (size_t i = 0; i < candidates.size(); ++i) {
                if (i) listing += "; ";
                const auto& d = candidates[i];
                std::string ids = d.usb.has_value()
                                      ? (hexId(std::get<0>(*d.usb)) + ":" + hexId(std::get<1>(*d.usb)))
                                      : "no USB IDs";
                listing += d.name + " (" + ids + ") at " + d.node;
            }
            throw SeedError("multiple candidate devices found — set DEVICE_MATCH more precisely or pass --name: " +
                            listing);
        }
    }
    const auto& chosen = candidates[0];
    if (!chosen.usb.has_value())
        throw SeedError("device '" + chosen.name + "' reports no USB vendor/product — per-device seeding not possible");
    return RealDevice{chosen.name, std::get<0>(*chosen.usb), std::get<1>(*chosen.usb), std::get<2>(*chosen.usb),
                      chosen.node};
}

// Keep only the newest `maxBackups` files named `<basename>.bak-*` next to path; return deleted
// names. -1 = unlimited, 0 = backups disabled (no-op). Throws SeedError on an invalid value.
std::vector<std::string> pruneBackups(const std::string& path, int maxBackups) {
    try {
        return ::veloscroll::pruneBackups(path, maxBackups);
    } catch (const OpError& e) {
        throw SeedError(e.what());
    }
}

void printReport(const RealDevice& real, const std::vector<SeedReport>& reports) {
    std::cout << "real mouse : " << real.name << " (" << real.idsHex() << ") at " << real.node << std::endl;
    for (const auto& report : reports)
        for (const auto& note : report.live_notes) std::cout << "live       : " << note << std::endl;
    for (const auto& report : reports) {
        if (!report.target_section.has_value()) {
            std::cout << report.message << std::endl;
        } else {
            std::cout << report.target_section.value() << ":" << std::endl;
            if (report.changes.empty()) {
                std::cout << "  (no changes)" << std::endl;
            } else {
                for (const auto& [key, old, new_] : report.changes) {
                    std::string old_s = old.has_value() ? old.value() : "(none)";
                    std::string new_s = new_.has_value() ? new_.value() : "(removed)";
                    std::cout << "  " << key << ": " << old_s << " -> " << new_s << std::endl;
                }
            }
        }
    }
    for (const auto& report : reports)
        if (report.backup_path.has_value()) std::cout << "backup     : " << report.backup_path.value() << std::endl;
    for (const auto& report : reports)
        if (!report.pruned.empty()) std::cout << "pruned     : " << detail::join(report.pruned, ", ") << std::endl;
}

// The CLI core (port of main()). The real binary's main() runs veloscroll::startup() (the
// import-time config load/check/apply) before calling this; this reads the loaded globals.
int run(const std::vector<std::string>& args) {
    if (geteuidFn() == 0) {
        std::cerr << "veloscroll-seed: refusing to run as root — it would target /root/.config; "
                     "run this as your desktop user instead"
                  << std::endl;
        return 1;
    }

    SeedArgs a;
    try {
        a = parseArgs(args);
    } catch (const UsageError& e) {
        std::cerr << "veloscroll-seed: error: " << e.what() << std::endl;
        return 2;
    }

    RealDevice real;
    try {
        real = discoverFn(g.values["DEVICE_MATCH"], as_str(g.values["NAME_MATCH"]), a.name);
    } catch (const SeedError& e) {
        std::cerr << "veloscroll-seed: " << e.what() << std::endl;
        return 1;
    }

    // BACKENDS registry: exact DE_WM value -> backend; only "kde-plasma" is supported so far.
    if (g.DE_WM != "kde-plasma") {
        std::cerr << "veloscroll-seed: unsupported DE_WM " << repr(v_str(g.DE_WM))
                  << " — supported values: 'kde-plasma'" << std::endl;
        return 1;
    }

    KdePlasmaBackend backend;
    std::vector<SeedReport> reports;
    int maxBackups = static_cast<int>(getInt("MAX_BACKUPS"));
    try {
        if (a.apply_only || a.remove_stale) {
            // Apply before removal so a cleanup failure can't leave the requested values unapplied.
            if (a.apply_only) reports.push_back(backend.applyOnly(real, g.VIRTUAL_NAME));
            if (a.remove_stale) reports.push_back(backend.removeStale(real, g.VIRTUAL_NAME, maxBackups));
        } else {
            reports.push_back(backend.seed(real, g.VIRTUAL_NAME, maxBackups));
        }
    } catch (const SeedError& e) {
        std::cerr << "veloscroll-seed: " << e.what() << std::endl;
        return 1;
    }

    printReport(real, reports);
    return 0;
}

}  // namespace veloscroll::seed
