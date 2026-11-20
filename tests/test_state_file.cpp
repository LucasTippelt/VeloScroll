// Integration tier: STATE_FILE (the /run/veloscroll/state JSON contract for GUIs) and DISTANCE_FILE,
// its high-rate companion — port of test_state_file.py. Uses the sim harness with
// VELOSCROLL_STATE_FILE / VELOSCROLL_DISTANCE_FILE pointed at tmp paths so the writers never touch /run.
#include "testutil.h"

#include <sys/stat.h>

using namespace veloscroll;
using vstest::DaemonTest;

namespace {
int feedCounter = 0;
std::string feedPath(const std::string& name) {
    return "/tmp/veloscroll-" + name + "-" + std::to_string(::getpid()) + "-" + std::to_string(feedCounter++);
}
bool fileExists(const std::string& path) {
    struct stat st;
    return ::stat(path.c_str(), &st) == 0;
}
std::string readFile(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
bool held() {
    std::lock_guard<std::mutex> lk(g.lock);
    return g.held;
}
}  // namespace

// ---------------- flag off: zero overhead, no file ever ----------------

TEST_F(DaemonTest, flag_off_writes_no_state_file) {
    std::string state = feedPath("state-off");
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim;  // STATE_FILE defaults to False; exercise every write call site
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // grab success + held transition (True)
        vstest::waitUntil([]() { return held(); });
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // ...and back to False
        vstest::waitUntil([]() { return !held(); });
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    EXPECT_FALSE(fileExists(state));
    ::remove(state.c_str());
}

// ---------------- startup apply with flag on: full document ----------------

TEST_F(DaemonTest, startup_apply_writes_full_document) {
    std::string state = feedPath("state-on");
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim("[veloscroll]\nCURVE = 0.75\nSTATE_FILE = true\n");
        vstest::waitUntil([state]() { return fileExists(state); });
        std::string data = readFile(state);
        EXPECT_NE(data.find("\"version\": \"2.1.0\""), std::string::npos);
        EXPECT_NE(data.find("\"pid\": " + std::to_string(::getpid())), std::string::npos);
        EXPECT_NE(data.find("\"config_path\": \"" + g.CONFIG_PATH + "\""), std::string::npos);
        EXPECT_NE(data.find("\"reload_ok\": true"), std::string::npos);
        EXPECT_NE(data.find("\"reload_error\": null"), std::string::npos);
        for (auto& key : daemonKeys())  // all 30 keys present
            EXPECT_NE(data.find("\"" + key + "\": "), std::string::npos) << key;
        EXPECT_NE(data.find("\"STATE_FILE\": true"), std::string::npos);
        EXPECT_NE(data.find("\"CURVE\": 0.75"), std::string::npos);
        vstest::waitUntil([state]() {
            return readFile(state).find("\"devices_grabbed\": [{") != std::string::npos;
        });
        data = readFile(state);
        EXPECT_NE(data.find("\"path\": \"sim://mouse\""), std::string::npos);
        EXPECT_NE(data.find("\"name\": \"Fallback Sim Mouse\""), std::string::npos);
        EXPECT_NE(data.find("\"vendor\": \"0x1234\""), std::string::npos);
        EXPECT_NE(data.find("\"product\": \"0x5678\""), std::string::npos);
        EXPECT_NE(data.find("\"active\": false"), std::string::npos);  // nothing held at startup
        EXPECT_NE(data.find("\"virtual_device_name\": \"veloscroll-mouse\""), std::string::npos);
        EXPECT_EQ(data.find("\"live\""), std::string::npos);  // live metrics live in the distance file
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::remove(state.c_str());
}

// ---------------- hot-reload toggling the flag mid-run ----------------

TEST_F(DaemonTest, hot_reload_flag_on_mid_run_creates_file) {
    std::string state = feedPath("state-hot");
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim("[veloscroll]\nCURVE = 0.7\n");  // flag off initially (code default)
        EXPECT_FALSE(fileExists(state));
        {
            std::ofstream f(g.CONFIG_PATH, std::ios::app);
            f << "STATE_FILE = true\n";
            f.close();
        }
        maybeReloadConfig();  // sim harness has no supervisor thread; drive the same reload directly
        vstest::waitUntil([state]() { return fileExists(state); });
        std::string data = readFile(state);
        EXPECT_NE(data.find("\"STATE_FILE\": true"), std::string::npos);
        EXPECT_NE(data.find("\"CURVE\": 0.7"), std::string::npos);
        EXPECT_NE(data.find("\"reload_ok\": true"), std::string::npos);
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::remove(state.c_str());
}

// ---------------- grab/release populate devices_grabbed ----------------

TEST_F(DaemonTest, grab_and_release_populate_devices) {
    std::string state = feedPath("state-grab");
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim("[veloscroll]\nCURVE = 0.75\nSTATE_FILE = true\n");
        vstest::waitUntil([state]() { return fileExists(state); });
        vstest::waitUntil([state]() {
            return readFile(state).find("\"devices_grabbed\": [{") != std::string::npos;
        });
        std::string data = readFile(state);
        EXPECT_NE(data.find("\"path\": \"sim://mouse\""), std::string::npos);
        EXPECT_NE(data.find("\"name\": \"Fallback Sim Mouse\""), std::string::npos);
        sim.dev()->close();  // device lost -> read_loop ends -> run()'s finally block publishes the release
        vstest::waitUntil([state]() { return readFile(state).find("\"devices_grabbed\": []") != std::string::npos; });
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::remove(state.c_str());
}

// ---------------- held transitions drive `active` ----------------

TEST_F(DaemonTest, held_transitions_drive_active) {
    std::string state = feedPath("state-active");
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim("[veloscroll]\nCURVE = 0.75\nSTATE_FILE = true\n");
        vstest::waitUntil([state]() { return fileExists(state); });
        EXPECT_NE(readFile(state).find("\"active\": false"), std::string::npos);  // idle at startup
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // press -> session engaged
        vstest::waitUntil([state]() { return readFile(state).find("\"active\": true") != std::string::npos; });
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // release -> session ended
        vstest::waitUntil([state]() { return readFile(state).find("\"active\": false") != std::string::npos; });
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::remove(state.c_str());
}

// ---------------- helpers for the distance / unit tiers ----------------

static const char* STATE_ON = "[veloscroll]\nCURVE = 0.75\nSTATE_FILE = true\n";
static const char* DISTANCE_ON = "[veloscroll]\nCURVE = 0.75\nSTATE_FILE = true\nDISTANCE_FILE = true\n";
static const char* DUAL_AXIS_INI =
    "[veloscroll]\nCURVE = 0.75\nSTATE_FILE = true\nDISTANCE_FILE = true\nSCROLL_BTN_H = BTN_EXTRA\n";

static double extractDouble(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\": ";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return -1e308;
    pos += needle.size();
    size_t end = pos;
    while (end < json.size() &&
           (std::isdigit((unsigned char)json[end]) || json[end] == '.' || json[end] == '-' ||
            json[end] == '+' || json[end] == 'e'))
        end++;
    try {
        return std::stod(json.substr(pos, end - pos));
    } catch (...) {
        return -1e308;
    }
}
static bool approxEq(double a, double b) { return std::abs(a - b) < 1e-9; }
static int64_t mtimeNs(const struct stat& st) {
    return (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
}

// ---------------- DISTANCE_FILE: high-rate per-axis distance feed ----------------

TEST_F(DaemonTest, distance_file_off_by_default_writes_nothing) {
    std::string state = feedPath("state-doff");
    std::string dist = feedPath("dist-doff");
    ::remove(state.c_str());
    ::remove(dist.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    ::setenv("VELOSCROLL_DISTANCE_FILE", dist.c_str(), 1);
    {
        vstest::SimHarness sim(STATE_ON);
        vstest::waitUntil([state]() { return fileExists(state); });
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);
        vstest::waitUntil([]() { return held(); });
        sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        EXPECT_FALSE(fileExists(dist));
        EXPECT_EQ(readFile(state).find("\"live\""), std::string::npos);
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::unsetenv("VELOSCROLL_DISTANCE_FILE");
    ::remove(state.c_str());
    ::remove(dist.c_str());
}

TEST_F(DaemonTest, distance_docs_track_both_axes_while_held) {
    std::string state = feedPath("state-dtrack");
    std::string dist = feedPath("dist-dtrack");
    ::remove(state.c_str());
    ::remove(dist.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    ::setenv("VELOSCROLL_DISTANCE_FILE", dist.c_str(), 1);
    {
        vstest::SimHarness sim(DUAL_AXIS_INI);
        vstest::waitUntil([dist]() { return fileExists(dist); });
        std::string data = readFile(dist);
        for (const char* k : {"version", "pid", "active", "mode", "distance_in_v", "distance_in_h",
                              "rate_nps", "ts"})
            EXPECT_NE(data.find("\"" + std::string(k) + "\""), std::string::npos) << k;
        EXPECT_NE(data.find("\"version\": \"2.1.0\""), std::string::npos);
        EXPECT_NE(data.find("\"pid\": " + std::to_string(::getpid())), std::string::npos);
        EXPECT_NE(data.find("\"active\": false"), std::string::npos);
        EXPECT_NE(data.find("\"mode\": null"), std::string::npos);
        EXPECT_TRUE(approxEq(extractDouble(data, "distance_in_v"), 0.0));
        EXPECT_TRUE(approxEq(extractDouble(data, "distance_in_h"), 0.0));

        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);
        vstest::waitUntil([dist]() {
            std::string d = readFile(dist);
            return d.find("\"active\": true") != std::string::npos &&
                   d.find("\"mode\": \"v\"") != std::string::npos;
        });
        sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);
        double dpi = getDouble("DPI");
        vstest::waitUntil([dist, dpi]() {
            std::string d = readFile(dist);
            return approxEq(extractDouble(d, "distance_in_v"), 480.0 / dpi) &&
                   approxEq(extractDouble(d, "distance_in_h"), 0.0);
        });
        data = readFile(dist);
        EXPECT_NE(data.find("\"rate_nps\": "), std::string::npos);
        struct stat st;
        ::stat(dist.c_str(), &st);
        EXPECT_EQ(st.st_mode & 511, 420);  // 0o777 / 0o644

        sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);
        vstest::waitUntil([dist]() { return readFile(dist).find("\"mode\": \"h\"") != std::string::npos; });
        sim.dev()->push(ecode::EV_REL, ecode::REL_X, 240);
        vstest::waitUntil([dist, dpi]() {
            std::string d = readFile(dist);
            return approxEq(extractDouble(d, "distance_in_h"), 240.0 / dpi) &&
                   approxEq(extractDouble(d, "distance_in_v"), 0.0);
        });

        sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 0);
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);
        vstest::waitUntil([dist]() {
            std::string d = readFile(dist);
            return d.find("\"active\": false") != std::string::npos &&
                   d.find("\"mode\": null") != std::string::npos &&
                   approxEq(extractDouble(d, "rate_nps"), 0.0);
        });
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::unsetenv("VELOSCROLL_DISTANCE_FILE");
    ::remove(state.c_str());
    ::remove(dist.c_str());
}

TEST_F(DaemonTest, distance_docs_update_continuously_while_held) {
    std::string state = feedPath("state-continuous");
    std::string dist = feedPath("dist-continuous");
    ::remove(state.c_str());
    ::remove(dist.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    ::setenv("VELOSCROLL_DISTANCE_FILE", dist.c_str(), 1);
    {
        vstest::SimHarness sim(std::string(DISTANCE_ON) + "TICK = 0.01\n");
        vstest::waitUntil([dist]() { return fileExists(dist); });
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);
        vstest::waitUntil([]() { return held(); });
        for (int i = 0; i < 480; i += 60) sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 60);
        double first = extractDouble(readFile(dist), "ts");
        std::set<int64_t> mtimes;
        struct stat st;
        ::stat(dist.c_str(), &st);
        mtimes.insert(mtimeNs(st));
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
        while (std::chrono::steady_clock::now() < deadline) {
            ::stat(dist.c_str(), &st);
            mtimes.insert(mtimeNs(st));
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        EXPECT_GE(mtimes.size(), 6);
        EXPECT_GT(extractDouble(readFile(dist), "ts"), first);
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::unsetenv("VELOSCROLL_DISTANCE_FILE");
    ::remove(state.c_str());
    ::remove(dist.c_str());
}

// ---------------- rejected reload flips reload_ok ----------------

TEST_F(DaemonTest, rejected_reload_reports_error_in_state) {
    std::string state = feedPath("state-reject");
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim(STATE_ON);
        vstest::waitUntil([state]() { return fileExists(state); });
        std::string data = readFile(state);
        EXPECT_NE(data.find("\"reload_ok\": true"), std::string::npos);
        EXPECT_NE(data.find("\"CURVE\": 0.75"), std::string::npos);
        {
            std::ofstream f(g.CONFIG_PATH);
            f << "[veloscroll]\nCURVE = abc\nSTATE_FILE = true\n";
            f.close();
        }
        maybeReloadConfig();
        vstest::waitUntil([state]() { return readFile(state).find("\"reload_ok\": false") != std::string::npos; });
        data = readFile(state);
        EXPECT_NE(data.find("CURVE"), std::string::npos);  // the error string names the bad key
        EXPECT_NE(data.find("\"CURVE\": 0.75"), std::string::npos);  // effective value unchanged
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::remove(state.c_str());
}

// ---------------- feed cleanup when flags are off (stale documents) ----------------

TEST_F(DaemonTest, startup_removes_stale_feed_files_when_flags_off) {
    std::string state = feedPath("state-stale");
    std::string dist = feedPath("dist-stale");
    ::remove(state.c_str());
    ::remove(dist.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    ::setenv("VELOSCROLL_DISTANCE_FILE", dist.c_str(), 1);
    {
        std::ofstream f(state);
        f << "{}";
        f.close();
    }
    {
        std::ofstream f(dist);
        f << "{}";
        f.close();
    }
    std::string base = state.substr(state.find_last_of('/') + 1);
    std::string orphan = "/tmp/." + base + ".tmp-99999";
    {
        std::ofstream f(orphan);
        f << "{";
        f.close();
    }
    std::string other = "/tmp/veloscroll-unrelated-" + std::to_string(::getpid()) + ".txt";
    {
        std::ofstream f(other);
        f << "keep me";
        f.close();
    }
    {
        vstest::SimHarness sim;  // flags default to False; the startup apply cleans up
        EXPECT_FALSE(fileExists(state));
        EXPECT_FALSE(fileExists(dist));
        EXPECT_FALSE(fileExists(orphan));
    }
    EXPECT_TRUE(fileExists(other));
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::unsetenv("VELOSCROLL_DISTANCE_FILE");
    ::remove(state.c_str());
    ::remove(dist.c_str());
    ::remove(orphan.c_str());
    ::remove(other.c_str());
}

TEST_F(DaemonTest, hot_reload_flag_off_removes_feed_file) {
    std::string state = feedPath("state-hotoff");
    std::string dist = feedPath("dist-hotoff");
    ::remove(state.c_str());
    ::remove(dist.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    ::setenv("VELOSCROLL_DISTANCE_FILE", dist.c_str(), 1);
    {
        vstest::SimHarness sim(DISTANCE_ON);
        vstest::waitUntil([state]() { return fileExists(state); });
        vstest::waitUntil([dist]() { return fileExists(dist); });
        {
            std::ofstream f(g.CONFIG_PATH);
            f << "[veloscroll]\nSTATE_FILE = false\nDISTANCE_FILE = false\n";
            f.close();
        }
        maybeReloadConfig();
        EXPECT_FALSE(fileExists(state));
        EXPECT_FALSE(fileExists(dist));
        {
            std::ofstream f(g.CONFIG_PATH);
            f << "[veloscroll]\nSTATE_FILE = true\nDISTANCE_FILE = true\n";
            f.close();
        }
        maybeReloadConfig();
        vstest::waitUntil([state]() { return fileExists(state); });
        vstest::waitUntil([dist]() { return fileExists(dist); });
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::unsetenv("VELOSCROLL_DISTANCE_FILE");
    ::remove(state.c_str());
    ::remove(dist.c_str());
}

// ---------------- unit: key parsing / validation / registry ----------------

TEST_F(DaemonTest, daemon_keys_include_gui_flags) {
    auto& keys = daemonKeys();
    bool has_state = false, has_dist = false;
    for (auto& k : keys) {
        if (k == "STATE_FILE") has_state = true;
        if (k == "DISTANCE_FILE") has_dist = true;
    }
    EXPECT_TRUE(has_state);
    EXPECT_TRUE(has_dist);
    EXPECT_EQ(keys.size(), 30);
}

TEST_F(DaemonTest, distance_file_key_parse_and_check) {
    std::string p = "/tmp/veloscroll-dist-key-" + std::to_string(::getpid()) + ".ini";
    {
        std::ofstream f(p);
        f << "[veloscroll]\nDISTANCE_FILE = true\n";
        f.close();
    }
    g.CONFIG_PATH = p;
    auto values = loadConfig();
    EXPECT_TRUE(is_bool(values.at("DISTANCE_FILE")) && as_bool(values.at("DISTANCE_FILE")));
    EXPECT_TRUE(checkConfig(values).empty());
    {
        std::ofstream f(p);
        f << "[veloscroll]\nDISTANCE_FILE = none\n";
        f.close();
    }
    try {
        loadConfig();
        FAIL() << "expected ConfigError";
    } catch (const ConfigError& exc) {
        EXPECT_NE(std::string(exc.what()).find("DISTANCE_FILE"), std::string::npos);
    }
    auto bad = defaults();
    bad["DISTANCE_FILE"] = v_str("true");
    bool found = false;
    for (auto& err : checkConfig(bad))
        if (err.find("DISTANCE_FILE") != std::string::npos) found = true;
    EXPECT_TRUE(found);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, state_file_key_parse_and_check) {
    std::string p = "/tmp/veloscroll-state-key-" + std::to_string(::getpid()) + ".ini";
    {
        std::ofstream f(p);
        f << "[veloscroll]\nSTATE_FILE = true\n";
        f.close();
    }
    g.CONFIG_PATH = p;
    auto values = loadConfig();
    EXPECT_TRUE(is_bool(values.at("STATE_FILE")) && as_bool(values.at("STATE_FILE")));
    EXPECT_TRUE(checkConfig(values).empty());
    {
        std::ofstream f(p);
        f << "[veloscroll]\nSTATE_FILE = none\n";
        f.close();
    }
    try {
        loadConfig();
        FAIL() << "expected ConfigError";
    } catch (const ConfigError& exc) {
        EXPECT_NE(std::string(exc.what()).find("STATE_FILE"), std::string::npos);
    }
    auto bad = defaults();
    bad["STATE_FILE"] = v_str("true");
    bool found = false;
    for (auto& err : checkConfig(bad))
        if (err.find("STATE_FILE") != std::string::npos) found = true;
    EXPECT_TRUE(found);
    ::remove(p.c_str());
}

// ---------------- unit: writer guard + serialization contract ----------------

TEST_F(DaemonTest, writer_is_noop_when_flag_off) {
    std::string state = feedPath("state-noop");
    ::remove(state.c_str());
    g.STATE_PATH = state;
    g.state_writing = true;
    g.values["STATE_FILE"] = v_bool(false);
    writeState();
    EXPECT_FALSE(fileExists(state));
    ::remove(state.c_str());
}

TEST_F(DaemonTest, writer_is_noop_when_daemon_loop_not_running) {
    std::string state = feedPath("state-noloop");
    ::remove(state.c_str());
    g.STATE_PATH = state;
    g.values["STATE_FILE"] = v_bool(true);
    EXPECT_FALSE(g.state_writing);
    writeState();
    EXPECT_FALSE(fileExists(state));
    ::remove(state.c_str());
}

TEST_F(DaemonTest, distance_writer_is_noop_when_flag_off_or_loop_not_running) {
    std::string dist = feedPath("dist-noop");
    ::remove(dist.c_str());
    g.DISTANCE_PATH = dist;
    g.state_writing = true;
    g.values["DISTANCE_FILE"] = v_bool(false);
    writeDistance();
    EXPECT_FALSE(fileExists(dist));
    g.values["DISTANCE_FILE"] = v_bool(true);
    g.state_writing = false;
    writeDistance();
    EXPECT_FALSE(fileExists(dist));
    ::remove(dist.c_str());
}

TEST_F(DaemonTest, write_state_serializes_contract_fields) {
    std::string state = feedPath("state-serialize");
    ::remove(state.c_str());
    g.STATE_PATH = state;
    g.CONFIG_PATH = "/tmp/veloscroll-nonexistent-" + std::to_string(::getpid()) + ".ini";  // does not exist
    g.values["STATE_FILE"] = v_bool(true);
    g.state_writing = true;
    g.values["DEVICE_MATCH"] = v_pair(0x46d, 0xc084);
    {
        std::lock_guard<std::mutex> lk(g.lock);
        writeStateNolock();
    }
    writeState();
    std::string data = readFile(state);
    EXPECT_NE(data.find("\"version\": \"2.1.0\""), std::string::npos);
    EXPECT_NE(data.find("\"pid\": " + std::to_string(::getpid())), std::string::npos);
    EXPECT_NE(data.find("\"config_path\": \"" + g.CONFIG_PATH + "\""), std::string::npos);
    EXPECT_NE(data.find("\"config_mtime_ns\": 0"), std::string::npos);
    EXPECT_NE(data.find("\"reload_ok\": true"), std::string::npos);
    EXPECT_NE(data.find("\"reload_error\": null"), std::string::npos);
    for (auto& key : daemonKeys()) EXPECT_NE(data.find("\"" + key + "\": "), std::string::npos) << key;
    EXPECT_NE(data.find("[1133, 49284]"), std::string::npos);  // DEVICE_MATCH = [0x46d, 0xc084]
    EXPECT_NE(data.find("\"DISABLED_BTN\": null"), std::string::npos);
    EXPECT_NE(data.find("\"active\": false"), std::string::npos);
    EXPECT_NE(data.find("\"devices_grabbed\": []"), std::string::npos);
    EXPECT_NE(data.find("\"virtual_device_name\": \"veloscroll-mouse\""), std::string::npos);
    EXPECT_EQ(data.find("\"live\""), std::string::npos);
    struct stat st;
    ::stat(state.c_str(), &st);
    EXPECT_EQ(st.st_mode & 511, 420);  // 0o777 / 0o644
    ::remove(state.c_str());
}
