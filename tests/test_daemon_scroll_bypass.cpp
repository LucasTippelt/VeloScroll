// Integration tier: Scroll Bypass latch — DISABLED_BTN as a runtime latch that bypasses velocity
// scrolling entirely (v2.1.0) — port of test_daemon_scroll_bypass.py.
#include "testutil.h"

#include <sys/stat.h>

using namespace veloscroll;
using vstest::DaemonTest;
using vsfakes::UiWrite;

namespace {
const char* BYPASS_INI = "[veloscroll]\nDISABLED_BTN = BTN_TASK\n";

bool latch() {
    std::lock_guard<std::mutex> lk(g.lock);
    return g.scroll_bypass;
}
bool held() {
    std::lock_guard<std::mutex> lk(g.lock);
    return g.held;
}
std::vector<UiWrite> emissions(const std::vector<UiWrite>& writes) {
    std::vector<UiWrite> out;
    for (auto& w : writes)
        if (!w.is_event) out.push_back(w);
    return out;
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
}  // namespace

// ---------------- latch basics ----------------

TEST_F(DaemonTest, latch_starts_false_and_toggles_on_press_edge) {
    vstest::SimHarness sim(BYPASS_INI);
    EXPECT_FALSE(latch());  // always starts false per daemon start
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // press edge latches on
    vstest::waitUntil([]() { return latch(); });
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 0);  // release is a no-op while latched
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_TRUE(latch());
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 2);  // key repeat is too
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_TRUE(latch());
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // next press edge latches off
    vstest::waitUntil([]() { return !latch(); });
}

TEST_F(DaemonTest, latched_scroll_buttons_motion_and_wheel_pass_through_verbatim) {
    vstest::SimHarness sim(std::string(BYPASS_INI) + "SCROLL_BTN_H = BTN_EXTRA\n");
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch on
    vstest::waitUntil([]() { return latch(); });
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // "held" scroll button while bypassed: passes through
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // motion follows a held scroll button but is never accumulated
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // the H button passes through too
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, -240);  // ...in both axes
    const int codes[] = {ecode::REL_WHEEL, ecode::REL_WHEEL_HI_RES, ecode::REL_HWHEEL, ecode::REL_HWHEEL_HI_RES};
    const int vals[] = {1, -2, 3, -4};
    for (int i = 0; i < 4; i++) sim.dev()->push(ecode::EV_REL, codes[i], vals[i]);
    std::this_thread::sleep_for(std::chrono::milliseconds(350));  // many ticks: zero velocity output
    EXPECT_FALSE(held());  // no session was ever engaged

    auto writes = sim.ui()->writes();
    EXPECT_TRUE(emissions(writes).empty());  // not a single wheel emission
    EXPECT_EQ(writes, (std::vector<UiWrite>{
        {ecode::EV_KEY, ecode::BTN_SIDE, 1, true},
        {ecode::EV_REL, ecode::REL_Y, 480, true},
        {ecode::EV_KEY, ecode::BTN_EXTRA, 1, true},
        {ecode::EV_REL, ecode::REL_X, -240, true},
        {ecode::EV_REL, ecode::REL_WHEEL, 1, true},
        {ecode::EV_REL, ecode::REL_WHEEL_HI_RES, -2, true},
        {ecode::EV_REL, ecode::REL_HWHEEL, 3, true},
        {ecode::EV_REL, ecode::REL_HWHEEL_HI_RES, -4, true},
    }));
}

TEST_F(DaemonTest, latch_off_restores_hold_to_scroll_on_next_fresh_press) {
    vstest::SimHarness sim(BYPASS_INI);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch on
    vstest::waitUntil([]() { return latch(); });
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // scroll button passes through while latched (no session)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(held());
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch off
    vstest::waitUntil([]() { return !latch(); });
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // stale release edge is consumed without re-arming
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_FALSE(held());

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // next fresh press starts a clean hold session
    vstest::waitUntil([]() { return held(); });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // motion scrolls again
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    int hi_total = 0;
    for (auto& w : emissions(sim.ui()->writes()))
        if (w.code == ecode::REL_WHEEL_HI_RES) hi_total += w.value;
    EXPECT_LT(hi_total, 0);  // down-movement scrolls down — normal hold-to-scroll restored
}

// ---------------- latch-on mid-session drops the session; no re-arm on latch-off ----------------

TEST_F(DaemonTest, latch_on_mid_session_drops_it_and_still_held_button_does_not_rearm) {
    vstest::SimHarness sim(BYPASS_INI);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // engage a normal hold session
    vstest::waitUntil([]() { return held(); });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 4000);  // full-scale motion -> steady max-rate emission
    vstest::waitUntil([&]() { return !emissions(sim.ui()->writes()).empty(); });

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch on mid-session: drops it fresh
    vstest::waitUntil([]() { return !held(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    int n = (int)sim.ui()->writes().size();

    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // scroll button still down while latched: passes through
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    EXPECT_FALSE(held());

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch off — still-held scroll button does NOT re-arm
    vstest::waitUntil([]() { return !latch(); });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // motion stays inert
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    EXPECT_FALSE(held());

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // release is consumed without re-arming
    vstest::waitUntil([]() { return !held(); });
    int n2 = (int)sim.ui()->writes().size();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    auto writes = sim.ui()->writes();
    std::vector<UiWrite> tail(writes.begin() + n, writes.begin() + n2);
    EXPECT_EQ(tail, (std::vector<UiWrite>{
        {ecode::EV_REL, ecode::REL_Y, 480, true},
        {ecode::EV_REL, ecode::REL_Y, 480, true},
    }));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // next fresh press starts clean
    vstest::waitUntil([]() { return held(); });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    auto writes2 = sim.ui()->writes();  // re-read: includes the fresh-press emissions
    int hi_total = 0;
    for (auto& w : emissions(std::vector<UiWrite>(writes2.begin() + n2, writes2.end())))
        if (w.code == ecode::REL_WHEEL_HI_RES) hi_total += w.value;
    EXPECT_LT(hi_total, 0);  // hold-to-scroll fully restored
}

// ---------------- state document carries the additive `bypass` field ----------------

TEST_F(DaemonTest, state_document_carries_bypass_field_across_toggles) {
    std::string state = "/tmp/veloscroll-bypass-state-" + std::to_string(::getpid());
    ::remove(state.c_str());
    ::setenv("VELOSCROLL_STATE_FILE", state.c_str(), 1);
    {
        vstest::SimHarness sim(std::string(BYPASS_INI) + "STATE_FILE = true\n");
        vstest::waitUntil([state]() { return fileExists(state); });
        std::string data = readFile(state);
        EXPECT_NE(data.find("\"bypass\": false"), std::string::npos);  // idle at startup
        for (auto& key : daemonKeys())  // values dict shape unchanged — the latch is not a config value
            EXPECT_NE(data.find("\"" + key + "\": "), std::string::npos) << key;
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch on publishes without waiting for a reload
        vstest::waitUntil([state]() { return readFile(state).find("\"bypass\": true") != std::string::npos; });
        sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // ...and off again
        vstest::waitUntil([state]() { return readFile(state).find("\"bypass\": false") != std::string::npos; });
    }
    ::unsetenv("VELOSCROLL_STATE_FILE");
    ::remove(state.c_str());
}

// ---------------- hot-reload of DISABLED_BTN while latched clears the latch ----------------

TEST_F(DaemonTest, hot_reload_rebind_while_latched_clears_the_latch) {
    vstest::SimHarness sim(BYPASS_INI);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch on
    vstest::waitUntil([]() { return latch(); });
    {
        std::ofstream f(g.CONFIG_PATH);
        f << "[veloscroll]\nDISABLED_BTN = BTN_EXTRA\n";
        f.close();
    }
    vstest::StdoutCapture cap;
    maybeReloadConfig();  // rebind the key mid-latch -> accepted reload clears it
    EXPECT_FALSE(latch());
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // the new binding latches normally from here on
    vstest::waitUntil([]() { return latch(); });
    std::string out = cap.get();
    EXPECT_NE(out.find("bypass latch cleared by button-key change"), std::string::npos);
}

TEST_F(DaemonTest, hot_reload_none_while_latched_unsticks) {
    vstest::SimHarness sim(BYPASS_INI);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // latch on
    vstest::waitUntil([]() { return latch(); });
    {
        std::ofstream f(g.CONFIG_PATH);
        f << "[veloscroll]\nDISABLED_BTN = none\n";
        f.close();
    }
    maybeReloadConfig();
    EXPECT_FALSE(latch());  // the latch clears
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // the old key is now a plain pass-through button
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_FALSE(latch());

    EXPECT_EQ(sim.ui()->writes(), (std::vector<UiWrite>{{ecode::EV_KEY, ecode::BTN_TASK, 1, true}}));
}
