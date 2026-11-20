#include "seed/seed.h"
#include "seed/seed_internal.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "backup.h"
#include "errors.h"

namespace fs = std::filesystem;

namespace veloscroll::seed {

namespace {

const char* kDbusService = "org.kde.KWin";
const char* kDbusIface = "org.kde.KWin.InputDevice";
// kcminputrc ScrollMethod value -> (D-Bus property, KWin supports* flag)
const std::map<int, std::pair<std::string, std::string>> kScrollMethods = {
    {1, {"scrollEdge", "supportsScrollEdge"}},
    {2, {"scrollTwoFinger", "supportsScrollTwoFinger"}},
    {3, {"scrollOnButtonDown", "supportsScrollOnButtonDown"}},
};

std::string lowerFirst(const std::string& s) {
    if (s.empty()) return s;
    std::string r = s;
    r[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(r[0])));
    return r;
}

// Read + parse a kcminputrc (KConfig-style INI); throws SeedError on a read/parse failure.
IniFile readKconfig(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw SeedError("could not read " + path + ": " + std::strerror(errno));
    std::ostringstream ss;
    ss << f.rdbuf();
    try {
        return IniParser::parse(ss.str());
    } catch (const ConfigError& e) {
        throw SeedError("could not read " + path + ": " + e.what());
    }
}

// Rewrite in place (same inode), like KConfig's own saves — renaming the file would kill any
// inotify watch KWin holds on it. Matches KConfig's key=value style.
void writeInplace(const IniFile& file, const std::string& path) {
    std::string content;
    for (const auto& sec : file.sections) {
        content += "[" + sec.name + "]\n";
        for (const auto& [k, v] : sec.items) content += k + "=" + v + "\n";
        content += "\n";  // blank line after each section (configparser.write)
    }
    if (content.size() >= 2 && content.compare(content.size() - 2, 2, "\n\n") == 0)
        content.pop_back();  // KConfig files end with a single trailing newline
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << content;
}

int sectionIndex(const IniFile& file, const std::string& name) {
    for (size_t i = 0; i < file.sections.size(); ++i)
        if (file.sections[i].name == name) return static_cast<int>(i);
    return -1;
}

std::vector<std::string> sectionNames(const IniFile& file) {
    std::vector<std::string> names;
    for (const auto& sec : file.sections) names.push_back(sec.name);
    return names;
}

}  // namespace

SeedReport KdePlasmaBackend::seed(const RealDevice& real, const std::string& virtualName, int maxBackups) {
    std::string path = kcminputrcPath();
    std::error_code ec;
    if (!fs::exists(path, ec))
        return {"no per-device settings for " + real.name + " in kcminputrc — " + virtualName +
                      " will use system defaults",
                std::nullopt, {}, std::nullopt, {}, {}};

    IniFile cp = readKconfig(path);

    std::string source = libinputSection(real.vendor, real.product, real.name);
    std::string target = libinputSection(real.vendor, real.product, virtualName);
    if (sectionIndex(cp, source) < 0)
        return {"no per-device settings for " + real.name + " in kcminputrc — " + virtualName +
                      " will use system defaults",
                std::nullopt, {}, std::nullopt, {}, {}};

    // Copy all keys from the source group except Enabled (a disabled real mouse must not disable
    // the virtual device).
    std::vector<std::pair<std::string, std::string>> newOptions;
    for (const auto& [k, v] : cp.items(source))
        if (k != "Enabled") newOptions.emplace_back(k, v);

    std::vector<std::pair<std::string, std::string>> oldOptions;
    std::map<std::string, std::string> oldMap;
    int targetIdx = sectionIndex(cp, target);
    if (targetIdx >= 0)
        for (const auto& [k, v] : cp.items(target)) {
            oldOptions.emplace_back(k, v);
            oldMap[k] = v;
        }

    std::map<std::string, std::string> newMap;
    for (const auto& [k, v] : newOptions) newMap[k] = v;

    // Ordered unique keys: new_options keys first (in order), then old_options keys not already
    // listed (dict.fromkeys semantics).
    std::vector<std::string> keys;
    std::set<std::string> seen;
    for (const auto& [k, v] : newOptions)
        if (seen.insert(k).second) keys.push_back(k);
    for (const auto& [k, v] : oldOptions)
        if (seen.insert(k).second) keys.push_back(k);

    SeedReport rep;
    rep.target_section = target;
    for (const auto& key : keys) {
        auto oldIt = oldMap.find(key);
        auto newIt = newMap.find(key);
        std::optional<std::string> old;
        if (oldIt != oldMap.end()) old = oldIt->second;
        std::optional<std::string> new_;
        if (newIt != newMap.end()) new_ = newIt->second;
        if (old != new_) rep.changes.emplace_back(key, old, new_);
    }

    if (!rep.changes.empty()) {
        // Overwrite semantics: replace the target group (existing tweaks are reset; recoverable
        // from the backup while backups are enabled).
        if (maxBackups != 0) {  // MAX_BACKUPS = 0 disables backups entirely
            rep.backup_path = createBackup(path, false);
            try {
                rep.pruned = ::veloscroll::pruneBackups(path, maxBackups);
            } catch (const OpError& e) {
                throw SeedError(e.what());
            }
        }
        if (targetIdx >= 0) {
            cp.sections[targetIdx].items.clear();
        } else {
            cp.sections.push_back(IniSection{target, {}});
            targetIdx = static_cast<int>(cp.sections.size()) - 1;
        }
        for (const auto& [k, v] : newOptions) cp.sections[targetIdx].items.emplace_back(k, v);
        writeInplace(cp, path);
    }

    // Live-apply to the running session through KWin's D-Bus interface.
    rep.live_notes = liveApply(virtualName, newOptions);

    rep.message = rep.changes.empty() ? target + " already matches " + source
                                      : "seeded " + target + " from " + source;
    return rep;
}

SeedReport KdePlasmaBackend::applyOnly(const RealDevice& real, const std::string& virtualName) {
    std::string path = kcminputrcPath();
    std::error_code ec;
    if (!fs::exists(path, ec))
        throw SeedError("no kcminputrc at " + path + " — nothing to apply; run without --apply-only first");

    IniFile cp = readKconfig(path);

    std::string target = libinputSection(real.vendor, real.product, virtualName);
    if (sectionIndex(cp, target) < 0)
        throw SeedError("no per-device group for " + virtualName + " (" + target +
                        ") in kcminputrc — run without --apply-only first to create it");

    SeedReport rep;
    rep.message = "applied existing " + target + " from kcminputrc (no file changes)";
    rep.live_notes = liveApply(virtualName, cp.items(target));
    return rep;
}

SeedReport KdePlasmaBackend::removeStale(const RealDevice& real, const std::string& virtualName,
                                         int maxBackups) {
    std::string path = kcminputrcPath();
    std::error_code ec;
    if (!fs::exists(path, ec))
        return {"no kcminputrc at " + path + " — nothing to remove", std::nullopt, {}, std::nullopt, {}, {}};

    IniFile cp = readKconfig(path);

    std::string live = libinputSection(real.vendor, real.product, virtualName);
    std::string suffix = "][" + virtualName;
    std::vector<std::string> stale;
    for (const auto& name : sectionNames(cp))
        if (name.rfind("Libinput][", 0) == 0 && name.size() >= suffix.size() &&
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0 && name != live)
            stale.push_back(name);
    if (stale.empty())
        return {"no stale veloscroll-mouse groups found — nothing to remove", std::nullopt, {},
                std::nullopt, {}, {}};

    SeedReport rep;
    if (maxBackups != 0) {  // MAX_BACKUPS = 0 disables backups entirely
        rep.backup_path = createBackup(path, false);
        try {
            rep.pruned = ::veloscroll::pruneBackups(path, maxBackups);
        } catch (const OpError& e) {
            throw SeedError(e.what());
        }
    }
    for (const auto& s : stale) {
        auto it = std::find_if(cp.sections.begin(), cp.sections.end(),
                               [&](const IniSection& sec) { return sec.name == s; });
        if (it != cp.sections.end()) cp.sections.erase(it);
    }
    writeInplace(cp, path);
    std::vector<std::string> sortedStale = stale;
    std::sort(sortedStale.begin(), sortedStale.end());
    std::string listing;
    for (size_t i = 0; i < sortedStale.size(); ++i) {
        if (i) listing += ", ";
        listing += "[" + sortedStale[i] + "]";
    }
    rep.message = "removed " + std::to_string(stale.size()) +
                  " stale veloscroll-mouse group(s) from kcminputrc: " + listing;
    return rep;
}

std::vector<std::string> KdePlasmaBackend::liveApply(
    const std::string& virtualName, const std::vector<std::pair<std::string, std::string>>& options) {
    std::string busctl = whichFn("busctl");
    const char* dbusAddr = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!dbusAddr || *dbusAddr == '\0')
        return {"no D-Bus session bus — live apply skipped; the settings take effect when the device "
                "next registers (or after re-login)"};
    if (busctl.empty())
        return {"busctl not found — live apply skipped; the settings are in kcminputrc only"};
    auto node = virtualNodeFn(virtualName);
    if (!node.has_value())
        return {virtualName + " not registered with KWin (is veloscroll running?) — live apply "
                "skipped; re-run after starting it"};
    std::string path = "/org/kde/KWin/InputDevice/" + node.value();
    if (dbusGet(busctl, path, "name") != virtualName)
        return {virtualName + " not found among KWin's input devices — live apply skipped; the "
                "settings are in kcminputrc only"};

    std::vector<std::string> applied, failed;
    auto setProp = [&](const std::string& prop, const std::string& typ, const std::string& value) {
        // busctl scans its whole argv with getopt; '--' keeps negative values like -0.4 from being
        // parsed as options.
        BusctlResult r = runCmdFn({busctl, "--user", "call", kDbusService, path,
                                   "org.freedesktop.DBus.Properties", "Set", "ssv",
                                   kDbusIface, prop, typ, "--", value});
        if (r.rc == 0) {
            applied.push_back(prop + "=" + value);
        } else {
            std::string err = detail::trim(r.stderr);
            failed.push_back(prop + ": " + (err.empty() ? "set failed" : err));
        }
    };

    std::map<std::string, std::string> optMap;
    for (const auto& [k, v] : options) optMap[k] = v;

    for (const auto& [key, value] : options) {
        if (key == "PointerAcceleration") {
            setProp("pointerAcceleration", "d", value);
        } else if (key == "PointerAccelerationProfile") {
            // kcminputrc int -> KWin's two booleans (1 = flat, 2 = adaptive).
            if (value == "1") {
                setProp("pointerAccelerationProfileFlat", "b", "true");
                setProp("pointerAccelerationProfileAdaptive", "b", "false");
            } else if (value == "2") {
                setProp("pointerAccelerationProfileAdaptive", "b", "true");
                setProp("pointerAccelerationProfileFlat", "b", "false");
            }
        } else if (key == "ScrollFactor") {
            setProp("scrollFactor", "d", value);
        } else if (key == "MiddleButtonEmulation") {
            setProp("middleEmulation", "b", detail::lower(value));
        } else if (key == "NaturalScroll" || key == "LeftHanded") {
            setProp(lowerFirst(key), "b", detail::lower(value));
        } else if (key == "ScrollMethod") {
            int method = 0;
            try {
                method = std::stoi(value);
            } catch (...) {
                continue;
            }
            if (kScrollMethods.find(method) == kScrollMethods.end())
                continue;  // 0 = none (KWin's default); unknown values are file-only
            std::map<int, bool> supported;
            for (const auto& [m, pair] : kScrollMethods)
                supported[m] = (dbusGet(busctl, path, pair.second) == "true");
            for (const auto& [m, pair] : kScrollMethods) {
                if (!supported[m]) continue;  // the device cannot do this method
                setProp(pair.first, "b", (m == method) ? "true" : "false");
                if (m == 3 && method == 3) {
                    auto btnIt = optMap.find("ScrollButton");
                    if (btnIt != optMap.end() && !btnIt->second.empty())
                        setProp("scrollButton", "u", btnIt->second);
                }
            }
        }
        // Any other key (TapToClick etc.) is persisted to kcminputrc; no D-Bus mapping here.
    }

    std::vector<std::string> notes;
    if (!applied.empty()) notes.push_back("applied live via KWin: " + detail::join(applied, ", "));
    for (const auto& msg : failed)
        notes.push_back("LIVE APPLY FAILED — " + msg + " (the value is still saved to kcminputrc)");
    return notes;
}

std::optional<std::string> KdePlasmaBackend::dbusGet(const std::string& busctl, const std::string& path,
                                                     const std::string& prop) {
    BusctlResult r = runCmdFn({busctl, "--user", "get-property", kDbusService, path, kDbusIface, prop});
    if (r.rc != 0) return std::nullopt;
    std::string out = detail::trim(r.stdout);
    size_t sp = out.find(' ');
    if (sp == std::string::npos) return std::nullopt;
    std::string typ = out.substr(0, sp);
    std::string rest = detail::trim(out.substr(sp + 1));
    if (rest.empty()) return std::nullopt;
    if (typ == "s") return detail::stripQuotes(rest);
    return rest;
}

}  // namespace veloscroll::seed
