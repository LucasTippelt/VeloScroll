#ifndef VELOSCROLL_SEED_H
#define VELOSCROLL_SEED_H

// The veloscroll-seed helper: copies the real mouse's per-device pointer settings from the
// desktop environment (KDE Plasma's kcminputrc) into the veloscroll-mouse virtual device, and
// applies them to a running session via KWin's D-Bus interface. The C++ port of
// helpers/veloscroll_seed.py.

#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "config.h"      // Value, g, getInt
#include "ini_parser.h"  // IniFile, IniSection, ConfigError

namespace veloscroll::seed {

// A real mouse discovered from sysfs (port of RealDevice).
struct RealDevice {
    std::string name;
    int vendor = 0, product = 0, version = 0;
    std::string node;
    std::string idsHex() const;  // "0x46d:0xc084"
};

// One input device scanned from sysfs (port of _Candidate).
struct Candidate {
    std::string name;
    std::string node;
    std::optional<std::tuple<int, int, int>> usb;  // (vendor, product, version); nullopt if not a USB-bus device
    bool rel = false;
};

// What a backend operation did (port of SeedReport).
struct SeedReport {
    std::string message;
    std::optional<std::string> target_section;
    std::vector<std::tuple<std::string, std::optional<std::string>, std::optional<std::string>>> changes;
    std::optional<std::string> backup_path;
    std::vector<std::string> pruned;
    std::vector<std::string> live_notes;
};

// Failure surfaced by the core as a one-line message (exit 1).
class SeedError : public std::runtime_error {
public:
    explicit SeedError(const std::string& msg) : std::runtime_error(msg) {}
};

// The result of a subprocess (busctl) call.
struct BusctlResult {
    int rc = 0;
    std::string stdout;
    std::string stderr;
};

// --- production helpers (the seams' defaults) ---
std::optional<std::tuple<int, int, int>> usbIds(const std::string& productField);
std::vector<Candidate> scanDevices();
std::optional<std::string> findVirtualNode(const std::string& virtualName);
std::string whichCmd(const std::string& name);
BusctlResult runSubprocess(const std::vector<std::string>& argv);

// --- injectable seams (production defaults; tests override, resetSeams() restores) ---
extern std::function<std::vector<Candidate>()> scanDevicesFn;
extern std::function<RealDevice(const Value&, const std::string&, const std::optional<std::string>&)> discoverFn;
extern std::function<std::string(const std::string&)> whichFn;
extern std::function<BusctlResult(const std::vector<std::string>&)> runCmdFn;
extern std::function<std::optional<std::string>(const std::string&)> virtualNodeFn;
extern std::function<int()> geteuidFn;
void resetSeams();

// --- core (DE-agnostic) ---
bool selected(const Candidate& d, const Value& deviceMatch, const std::string& nameMatch,
              const std::optional<std::string>& nameOverride);
RealDevice discoverRealMouse(const Value& deviceMatch, const std::string& nameMatch,
                             const std::optional<std::string>& nameOverride);
std::string kcminputrcPath();
std::string libinputSection(int vendor, int product, const std::string& name);
std::vector<std::string> pruneBackups(const std::string& path, int maxBackups);  // throws SeedError

// --- backends ---
class KdePlasmaBackend {
public:
    SeedReport seed(const RealDevice& real, const std::string& virtualName, int maxBackups);
    SeedReport applyOnly(const RealDevice& real, const std::string& virtualName);
    SeedReport removeStale(const RealDevice& real, const std::string& virtualName, int maxBackups);
    std::vector<std::string> liveApply(const std::string& virtualName,
                                       const std::vector<std::pair<std::string, std::string>>& options);

private:
    std::optional<std::string> dbusGet(const std::string& busctl, const std::string& path, const std::string& prop);
};

// --- entry point ---
void printReport(const RealDevice& real, const std::vector<SeedReport>& reports);
int run(const std::vector<std::string>& args);

}  // namespace veloscroll::seed

#endif  // VELOSCROLL_SEED_H
