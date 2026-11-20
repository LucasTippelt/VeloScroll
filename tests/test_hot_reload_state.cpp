// Integration tier: in-process config hot-reload (maybeReloadConfig) and applyValues state-transition
// semantics — port of test_hot_reload_state.py. No threads: the reload is driven directly.
#include "testutil.h"

using namespace veloscroll;
using vstest::DaemonTest;

namespace {
std::string tmpCfg(const std::string& name, const std::string& content) {
    static int counter = 0;
    std::string p = "/tmp/veloscroll-" + name + "-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
    std::ofstream f(p);
    f << content;
    f.close();
    return p;
}
void rewrite(const std::string& p, const std::string& content) {
    std::ofstream f(p);
    f << content;
    f.close();
}
}  // namespace

// ---------------- basic reload cycle ----------------

TEST_F(DaemonTest, first_call_applies_and_unchanged_file_is_noop) {
    std::string p = tmpCfg("reload1", "[veloscroll]\nCURVE = 0.6\nINVERT = true\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    std::string out = cap.get();
    EXPECT_NE(out.find("config reloaded:"), std::string::npos);
    EXPECT_NE(out.find("CURVE 0.5->0.6"), std::string::npos);
    EXPECT_NE(out.find("INVERT False->True"), std::string::npos);
    EXPECT_DOUBLE_EQ(getDouble("CURVE"), 0.6);
    EXPECT_TRUE(getBool("INVERT"));

    maybeReloadConfig();  // mtime/size unchanged -> early return before parsing
    EXPECT_TRUE(cap.get().empty());
    ::remove(p.c_str());
}

TEST_F(DaemonTest, valid_live_change_applies_new_values) {
    std::string p = tmpCfg("reload2", "[veloscroll]\nCURVE = 0.6\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    cap.get();

    rewrite(p, "[veloscroll]\nCURVE = 0.9\nMIN_RATE = 8\n");  // size differs -> stat changed
    maybeReloadConfig();
    std::string out = cap.get();
    EXPECT_NE(out.find("config reloaded:"), std::string::npos);
    EXPECT_NE(out.find("CURVE 0.6->0.9"), std::string::npos);
    EXPECT_NE(out.find("MIN_RATE 4.0->8.0"), std::string::npos);  // floats repr as 4.0/8.0
    EXPECT_DOUBLE_EQ(getDouble("CURVE"), 0.9);
    EXPECT_DOUBLE_EQ(getDouble("MIN_RATE"), 8.0);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, unchanged_content_with_new_mtime_logs_nothing) {
    std::string p = tmpCfg("reload3", "[veloscroll]\nCURVE = 0.6\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    cap.get();

    rewrite(p, "[veloscroll]\nCURVE = 0.6\n");  // same bytes: stat may differ, values cannot
    maybeReloadConfig();
    EXPECT_TRUE(cap.get().empty());  // no "config reloaded:" line when nothing actually changed
    EXPECT_DOUBLE_EQ(getDouble("CURVE"), 0.6);
    ::remove(p.c_str());
}

// ---------------- rejection paths ----------------

TEST_F(DaemonTest, malformed_file_rejected_once_not_retried_until_it_changes) {
    std::string p = tmpCfg("reload4", "[veloscroll]\nCURVE = 0.6\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    cap.get();

    rewrite(p, "[veloscroll]\nCURVE = abc\n");  // unparseable number
    maybeReloadConfig();
    std::string out = cap.get();
    EXPECT_NE(out.find("config reload rejected, keeping current values:"), std::string::npos);
    EXPECT_NE(out.find("CURVE"), std::string::npos);
    EXPECT_DOUBLE_EQ(getDouble("CURVE"), 0.6);  // old value kept

    maybeReloadConfig();  // stat already advanced -> a rejected parse is NOT retried
    EXPECT_TRUE(cap.get().empty());

    rewrite(p, "[veloscroll]\nCURVE = 0.8\n");  // fix it: reload succeeds on the next change
    maybeReloadConfig();
    out = cap.get();
    EXPECT_NE(out.find("config reloaded:"), std::string::npos);
    EXPECT_NE(out.find("CURVE 0.6->0.8"), std::string::npos);
    EXPECT_DOUBLE_EQ(getDouble("CURVE"), 0.8);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, check_config_failure_is_rejected_with_all_errors) {
    std::string p = tmpCfg("reload5", "[veloscroll]\nCURVE = 0.6\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    cap.get();

    rewrite(p, "[veloscroll]\nOUT_SMOOTH = 2\nCURVE_H = -1\n");  // parseable but semantically invalid
    maybeReloadConfig();
    std::string out = cap.get();
    EXPECT_NE(out.find("config reload rejected, keeping current values:"), std::string::npos);
    EXPECT_NE(out.find("OUT_SMOOTH must be in the range (0, 1]"), std::string::npos);
    EXPECT_NE(out.find("CURVE_H must be > 0"), std::string::npos);
    EXPECT_DOUBLE_EQ(getDouble("OUT_SMOOTH"), 0.8);
    EXPECT_TRUE(is_none(g.values["CURVE_H"]));  // old values kept
    ::remove(p.c_str());
}

TEST_F(DaemonTest, missing_file_logged_once_then_silent_until_recreated) {
    std::string p = tmpCfg("reload6", "[veloscroll]\nCURVE = 0.6\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    cap.get();

    ::remove(p.c_str());
    maybeReloadConfig();
    std::string out = cap.get();
    EXPECT_NE(out.find("config file missing — keeping current values"), std::string::npos);
    EXPECT_DOUBLE_EQ(getDouble("CURVE"), 0.6);  // current values kept

    maybeReloadConfig();  // still absent: the "gone" notice is not repeated
    EXPECT_TRUE(cap.get().empty());

    rewrite(p, "[veloscroll]\nCURVE = 0.9\n");  // recreated -> reloads normally again
    maybeReloadConfig();
    out = cap.get();
    EXPECT_NE(out.find("config reloaded:"), std::string::npos);
    EXPECT_NE(out.find("CURVE 0.6->0.9"), std::string::npos);
    ::remove(p.c_str());
}

// ---------------- LATENCY_LOG transitions ----------------

TEST_F(DaemonTest, latency_log_enable_resets_epoch_and_prints_model) {
    std::string p = tmpCfg("latlog1", "[veloscroll]\nLATENCY_LOG = true\n");
    g.CONFIG_PATH = p;
    g.lat.press_ts = 123.0;  // stale epoch state from a previous life
    vstest::StdoutCapture cap;
    maybeReloadConfig();  // must be wiped when LATENCY_LOG flips False->True
    std::string out = cap.get();
    EXPECT_TRUE(getBool("LATENCY_LOG"));
    EXPECT_FALSE(g.lat.press_ts.has_value());  // _lat_reset_hold ran on the enable transition
    std::string expected = "latency model: " + latencyModel();
    EXPECT_NE(out.find(expected), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, model_key_change_reprints_model_at_new_values) {
    std::string p = tmpCfg("latlog2", "[veloscroll]\nLATENCY_LOG = true\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    maybeReloadConfig();
    cap.get();

    rewrite(p, "[veloscroll]\nLATENCY_LOG = true\nTICK = 0.008\nOUT_SMOOTH = 0.5\n");
    maybeReloadConfig();
    std::string out = cap.get();
    EXPECT_NE(out.find("config reloaded:"), std::string::npos);
    EXPECT_NE(out.find("TICK 0.004->0.008"), std::string::npos);
    EXPECT_NE(out.find("OUT_SMOOTH 0.8->0.5"), std::string::npos);
    std::string expected = "latency model: " + latencyModel();  // recomputed from the now-applied globals
    EXPECT_NE(out.find(expected), std::string::npos);
    EXPECT_NE(expected.find("tick=8.0ms"), std::string::npos);  // sanity: the line reflects the new TICK
    ::remove(p.c_str());
}

// ---------------- applyValues D7 (live button/mode swap) ----------------

TEST_F(DaemonTest, d7_button_swap_clears_stuck_held_state) {
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.held = true;
        g.held_v = true;
        g.offset = 123.0;
        g.acc_notch = 55;
    }
    std::map<std::string, Value> values = defaults();
    values["SCROLL_BTN"] = v_int(ecode::BTN_TASK);  // differs from the current BTN_SIDE -> D7 path
    applyValues(values);
    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_FALSE(g.held || g.held_v || g.held_h);
        EXPECT_DOUBLE_EQ(g.offset, 0);
        EXPECT_DOUBLE_EQ(g.h_offset, 0);
        EXPECT_EQ(g.acc_notch, 0);
        EXPECT_TRUE(g.ticker_reset);
    }
    EXPECT_EQ(getInt("SCROLL_BTN"), (int64_t)ecode::BTN_TASK);
}

TEST_F(DaemonTest, d7_toggle_mode_flip_also_clears_held_state) {
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.held = true;
        g.held_h = true;
        g.mode = "h";
        g.h_offset = -80.0;
    }
    std::map<std::string, Value> values = defaults();
    values["TOGGLE_SCROLL"] = v_bool(true);  // scroll-mode switch -> D7 path
    applyValues(values);
    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_FALSE(g.held || g.held_v || g.held_h);
        EXPECT_DOUBLE_EQ(g.offset, 0);
        EXPECT_DOUBLE_EQ(g.h_offset, 0);
        EXPECT_EQ(g.acc_notch, 0);
    }
    EXPECT_TRUE(getBool("TOGGLE_SCROLL"));
}

TEST_F(DaemonTest, d7_vertical_h_flip_also_clears_held_state) {
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.held = true;
        g.held_v = true;
    }
    std::map<std::string, Value> values = defaults();
    values["VERTICAL_H"] = v_bool(true);  // vertical-H mode flip -> D7 path
    applyValues(values);
    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_FALSE(g.held || g.held_v || g.held_h);
        EXPECT_TRUE(g.ticker_reset);
    }
    EXPECT_TRUE(getBool("VERTICAL_H"));
}

TEST_F(DaemonTest, d7_button_swap_also_clears_stale_btn_left_down) {
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.held = true;
        g.btn_left_down = true;  // stale flag from a forced session reset while left was physically down
    }
    std::map<std::string, Value> values = defaults();
    values["SCROLL_BTN"] = v_int(ecode::BTN_TASK);  // differs from the current BTN_SIDE -> D7 path
    applyValues(values);
    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_FALSE(g.held || g.held_v || g.held_h);
        EXPECT_FALSE(g.btn_left_down);  // a stale flag can never arm drag mode on the next session
    }
}
