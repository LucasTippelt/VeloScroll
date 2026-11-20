#ifndef VELOSCROLL_SEED_TEST_H
#define VELOSCROLL_SEED_TEST_H

// Shared fixture + helpers for the veloscroll-seed tests (test_seed_backend.cpp, test_seed_cli.cpp).
// kcminputrc lives in a tmp XDG_CONFIG_HOME; DBUS_SESSION_BUS_ADDRESS is removed so liveApply takes
// its skip path unless a test sets it up deliberately via dbusHarness().

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "seed/seed.h"
#include "testutil.h"

namespace vstest {
namespace seed {

inline veloscroll::seed::Candidate cand(const std::string& name,
                                        const std::string& node = "/dev/input/event7",
                                        std::optional<std::tuple<int, int, int>> usb =
                                            std::make_tuple(0x46d, 0xc084, 1),
                                        bool rel = true) {
    return {name, node, usb, rel};
}

inline veloscroll::seed::RealDevice fakeRealDevice() {
    return {"Logitech PRO X", 0x46d, 0x4093, 1, "/dev/input/event7"};
}

inline const std::string SRC = "[Libinput][1133][16531][Logitech PRO X]\n"
                               "Enabled=true\nPointerAcceleration=-0.4\nScrollFactor=1.5\n";
inline const std::string TARGET_SEC = "Libinput][1133][16531][veloscroll-mouse";

inline const std::vector<std::pair<std::string, std::string>> FULL_OPTIONS = {
    {"PointerAcceleration", "-0.4"},
    {"PointerAccelerationProfile", "2"},
    {"ScrollFactor", "1.5"},
    {"MiddleButtonEmulation", "true"},
    {"NaturalScroll", "false"},
    {"LeftHanded", "true"},
    {"ScrollMethod", "3"},
    {"ScrollButton", "276"},
};

class SeedTest : public ::testing::Test {
protected:
    void SetUp() override {
        veloscroll::resetDaemon();
        veloscroll::seed::resetSeams();
        static int counter = 0;
        tmp_ = "/tmp/veloscroll-seed-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
        ::mkdir(tmp_.c_str(), 0755);
        ::setenv("XDG_CONFIG_HOME", tmp_.c_str(), 1);
        ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
    }
    void TearDown() override {
        veloscroll::seed::resetSeams();
        ::unsetenv("XDG_CONFIG_HOME");
        std::error_code ec;
        std::filesystem::remove_all(tmp_, ec);
        veloscroll::resetDaemon();
    }

    std::string tmp_;
    std::string kcminputrc() const { return tmp_ + "/kcminputrc"; }
    void writeKcminputrc(const std::string& content) {
        std::ofstream f(kcminputrc());
        f << content;
    }
    std::string readKcminputrc() const {
        std::ifstream f(kcminputrc(), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
    std::vector<std::string> listBackups() const {
        std::vector<std::string> out;
        std::error_code ec;
        for (auto& entry : std::filesystem::directory_iterator(tmp_, ec)) {
            std::string name = entry.path().filename().string();
            if (name.rfind("kcminputrc.bak-", 0) == 0) out.push_back(name);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // Fake the sysfs node + busctl. The sysfs device always advertises `virtualName` (so the node
    // is found); `dbusName` lets a test make KWin report a different name for that object path;
    // `failProp` makes one property Set fail with 'Access denied'. Recorded Sets land in dbusSets.
    std::vector<std::tuple<std::string, std::string, std::string>> dbusSets;
    void dbusHarness(const std::string& virtualName = "veloscroll-mouse",
                     std::optional<std::string> dbusName = std::nullopt,
                     std::optional<std::string> failProp = std::nullopt) {
        dbusSets.clear();
        veloscroll::seed::virtualNodeFn = [](const std::string&) -> std::optional<std::string> {
            return "event9";
        };
        ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/fake/bus", 1);
        veloscroll::seed::whichFn = [](const std::string& name) -> std::string {
            return name == "busctl" ? "/usr/bin/busctl" : "";
        };
        veloscroll::seed::runCmdFn = [this, dbusName, virtualName, failProp](
                                         const std::vector<std::string>& argv)
                                         -> veloscroll::seed::BusctlResult {
            if (argv.size() >= 3 && argv[2] == "get-property") {
                std::string prop = argv.back();
                std::string out;
                if (prop == "name") {
                    out = "s \"" + dbusName.value_or(virtualName) + "\"";
                } else if (prop == "supportsScrollEdge" || prop == "supportsScrollTwoFinger" ||
                           prop == "supportsScrollOnButtonDown") {
                    out = "b true";
                } else {
                    out = "s \"\"";
                }
                veloscroll::seed::BusctlResult r;
                r.rc = 0;
                r.stdout = out + "\n";
                r.stderr = "";
                return r;
            }
            // [busctl, --user, call, service, path, dbus-iface, Set, ssv, kwin-iface, prop, typ, --, value]
            std::string prop = argv[9];
            std::string typ = argv[10];
            std::string value = argv[12];
            dbusSets.emplace_back(prop, typ, value);
            veloscroll::seed::BusctlResult r;
            if (failProp.has_value() && prop == *failProp) {
                r.rc = 1;
                r.stdout = "";
                r.stderr = "Access denied";
            } else {
                r.rc = 0;
                r.stdout = "";
                r.stderr = "";
            }
            return r;
        };
    }
};

}  // namespace seed
}  // namespace vstest

#endif  // VELOSCROLL_SEED_TEST_H
