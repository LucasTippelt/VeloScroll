// Unit tier: latency model math (latencyModel), percentiles (pct), per-second line builder
// (latBuildLine) and kernel-timestamp sampling (latInputSample) — port of test_latency_model.py.
#include "testutil.h"

#include <chrono>
#include <cmath>

using namespace veloscroll;
using vstest::DaemonTest;

namespace {
double wallNow() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
InputEvent evAt(double t) {
    InputEvent ev;
    ev.sec = (int)t;
    ev.usec = (int)((t - (int)t) * 1e6);
    return ev;
}
}  // namespace

// ---------------- latencyModel ----------------

TEST_F(DaemonTest, model_at_defaults) {
    g.values["TICK"] = v_double(0.004);
    g.values["OUT_SMOOTH"] = v_double(0.8);
    g.values["MIN_RATE"] = v_double(4.0);
    std::string line = latencyModel();
    EXPECT_NE(line.find("tick=4.0ms"), std::string::npos);
    EXPECT_NE(line.find("tau=2.5ms"), std::string::npos);
    EXPECT_NE(line.find("63% response ~4.5ms"), std::string::npos);
    EXPECT_NE(line.find("95% ~9.5ms"), std::string::npos);
    EXPECT_NE(line.find("~2-6ms (1 tick)"), std::string::npos) << line;
}

TEST_F(DaemonTest, model_out_smooth_one_no_math_error) {
    g.values["TICK"] = v_double(0.004);
    g.values["OUT_SMOOTH"] = v_double(1.0);
    g.values["MIN_RATE"] = v_double(4.0);
    std::string line = latencyModel();
    EXPECT_NE(line.find("tau=0.0ms"), std::string::npos);
    EXPECT_NE(line.find("~2-6ms (1 tick)"), std::string::npos) << line;
}

TEST_F(DaemonTest, model_first_emit_over_50_tick_cap) {
    g.values["TICK"] = v_double(0.004);
    g.values["OUT_SMOOTH"] = v_double(0.2);
    g.values["MIN_RATE"] = v_double(0.01);
    std::string line = latencyModel();
    EXPECT_NE(line.find(">50 ticks"), std::string::npos) << line;
}

TEST_F(DaemonTest, model_multi_tick_plural_format) {
    g.values["TICK"] = v_double(0.010);
    g.values["OUT_SMOOTH"] = v_double(0.3);
    g.values["MIN_RATE"] = v_double(1.0);
    std::string line = latencyModel();
    EXPECT_NE(line.find("ticks)"), std::string::npos) << line;  // plural
}

// ---------------- pct (nearest-rank on pre-sorted input) ----------------

TEST_F(DaemonTest, pct_single_element) {
    std::vector<double> v = {5.0};
    EXPECT_EQ(pct(v, 95), 5.0);
}

TEST_F(DaemonTest, pct_0_to_99) {
    std::vector<double> s;
    for (int i = 0; i < 100; i++) s.push_back((double)i);
    EXPECT_EQ(pct(s, 50), 50.0);
    EXPECT_EQ(pct(s, 95), 94.0);
}

// ---------------- latBuildLine ----------------

TEST_F(DaemonTest, build_line_empty_window_is_none) {
    latResetWindows();
    EXPECT_FALSE(latBuildLine().has_value());
}

TEST_F(DaemonTest, build_line_periods_alone_are_not_activity) {
    latResetWindows();
    g.lat.periods.assign(250, 0.004);
    EXPECT_FALSE(latBuildLine().has_value());
}

TEST_F(DaemonTest, build_line_populated_window_segments_and_invariants) {
    latResetWindows();
    g.lat.input.clear();
    for (int i = 1; i <= 200; i++) g.lat.input.push_back(0.001 * i);
    g.lat.periods.assign(250, 0.004);
    g.lat.overrun_max = 0.006;
    g.lat.overruns = 3;
    g.lat.press_emit = {0.0078, 0.0091};
    g.lat.crossing_emit = {0.0039};
    g.lat.uinput_max = 0.0004;
    auto lineOpt = latBuildLine();
    ASSERT_TRUE(lineOpt.has_value());
    std::string line = *lineOpt;
    EXPECT_EQ(line.rfind("latency: input p50=", 0), 0) << line;
    EXPECT_NE(line.find("tick period=4.0ms overrun_max=6.0ms overruns=3"), std::string::npos) << line;
    EXPECT_NE(line.find("press->emit="), std::string::npos) << line;
    EXPECT_NE(line.find("crossing->emit=3.9ms (n=2)"), std::string::npos) << line;
    EXPECT_NE(line.find("uinput_write_max=0.4ms"), std::string::npos) << line;
}

TEST_F(DaemonTest, build_line_uinput_segment_only_when_positive) {
    latResetWindows();
    g.lat.input = {0.001};
    auto lineOpt = latBuildLine();
    std::string line = lineOpt ? *lineOpt : "";
    EXPECT_EQ(line.find("uinput_write_max"), std::string::npos);
}

// ---------------- latInputSample ----------------

TEST_F(DaemonTest, input_sample_zero_ts_skipped_and_offset_unset) {
    latResetWindows();
    double now = monoNow();
    InputEvent ev;
    ev.sec = 0;
    ev.usec = 0;
    latInputSample(ev, now);
    EXPECT_EQ(g.lat.input.size(), 0);
    EXPECT_FALSE(g.lat.ts_offset.has_value());  // no valid event yet -> offset never set
}

TEST_F(DaemonTest, input_sample_valid_event_appends_sane_delta) {
    latResetWindows();
    double now = monoNow();
    double t = wallNow();
    latInputSample(evAt(t), now);
    ASSERT_EQ(g.lat.input.size(), 1);
    EXPECT_GE(g.lat.input[0], 0.0);
    EXPECT_LT(g.lat.input[0], 5.0);
}

TEST_F(DaemonTest, input_sample_stale_offset_recalibrates_once) {
    latResetWindows();
    double now = monoNow();
    double t = wallNow();
    latInputSample(evAt(t), now);  // calibrate offset correctly
    ASSERT_TRUE(g.lat.ts_offset.has_value());
    double good_off = *g.lat.ts_offset;

    g.lat.ts_offset = good_off + 7200.0;  // simulate a stale (2 h off) calibration
    latInputSample(evAt(t), now);  // same wall-clock event, fresh monotonic read
    EXPECT_EQ(g.lat.input.size(), 2);  // recalibrated once -> sample accepted
    EXPECT_LT(std::abs(*g.lat.ts_offset - good_off), 5.0);  // offset re-anchored to the current clock
}

TEST_F(DaemonTest, input_sample_unusable_timestamps_disable_metric_with_one_warning) {
    latResetWindows();
    double now = monoNow();
    double t = wallNow();
    latInputSample(evAt(t), now);  // calibrate

    double bad_ts = t - 7200.0;  // two hours stale: wrong before AND after recalibration
    vstest::StdoutCapture cap;
    latInputSample(evAt(bad_ts), monoNow());
    EXPECT_FALSE(g.lat.input_ok);
    EXPECT_NE(cap.get().find("latency input metric disabled: kernel event timestamps do not match the wall-clock domain"),
              std::string::npos);
    EXPECT_EQ(g.lat.input.size(), 1);  // the bad sample was dropped

    latInputSample(evAt(t), monoNow());  // once disabled, nothing is sampled again
    EXPECT_EQ(g.lat.input.size(), 1);
}
