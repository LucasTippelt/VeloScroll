// Integration tier: full daemon loops (run() + ticker) against a fake device and UInput recorder,
// hold-mode scrolling — port of test_daemon_scroll.py.
#include "testutil.h"

#include <cmath>

using namespace veloscroll;
using vstest::DaemonTest;
using vsfakes::UiWrite;

namespace {

struct DaemonState {
    bool held, held_v, held_h;
    std::string mode;
    double offset, h_offset;
    int64_t acc_notch;
    bool ticker_reset;
};

DaemonState readState() {
    std::lock_guard<std::mutex> lk(g.lock);
    return {g.held, g.held_v, g.held_h, g.mode, g.offset, g.h_offset, g.acc_notch, g.ticker_reset};
}

// Sum the hi-res and coarse wheel emits (3-tuples / is_event==false) for the given codes.
std::pair<int, int> wheelTotals(const std::vector<UiWrite>& writes, int hiCode, int coarseCode) {
    int hi = 0, coarse = 0;
    for (auto& w : writes) {
        if (!w.is_event && w.type == ecode::EV_REL) {
            if (w.code == hiCode) hi += w.value;
            else if (w.code == coarseCode) coarse += w.value;
        }
    }
    return {hi, coarse};
}

void press(vstest::SimHarness& sim, int code) {
    sim.dev()->push(ecode::EV_KEY, code, 1);
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held;
    });
}

void release(vstest::SimHarness& sim, int code) {
    sim.dev()->push(ecode::EV_KEY, code, 0);
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return !g.held;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));  // a few ticks: emitter provably silent
}

}  // namespace

// ---------------- vertical hold-mode scrolling ----------------

TEST_F(DaemonTest, down_motion_emits_negative_wheel_with_exact_notch_math) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 4000);  // full-scale down-movement
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_SIDE);

    auto writes = sim.ui()->writes();
    auto [hi_total, coarse_total] = wheelTotals(writes, ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_LT(hi_total, 0);  // mouse down -> scroll down (negative), v-mode convention
    EXPECT_GE(std::abs(hi_total), 120);
    int64_t acc;
    {
        std::lock_guard<std::mutex> lk(g.lock);
        acc = g.acc_notch;
    }
    // emit_scroll() invariant: every hi-res count became a whole 120-count notch or remains in acc_notch
    EXPECT_EQ(coarse_total * 120 + acc, hi_total);
    EXPECT_LT(std::abs(acc), 120);
}

TEST_F(DaemonTest, motion_inside_deadzone_emits_nothing) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 16);  // total 24 counts — inside the 32-count deadzone
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 8);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    release(sim, ecode::BTN_SIDE);

    EXPECT_TRUE(sim.ui()->writes().empty());  // every pushed event was swallowed; nothing ever emitted
}

TEST_F(DaemonTest, offset_clamps_to_full) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 9999);  // far beyond FULL=4000 counts in a single event
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    release(sim, ecode::BTN_SIDE);

    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_DOUBLE_EQ(g.offset, g.FULL);  // clamped on accumulation; persists after release
    }
}

TEST_F(DaemonTest, invert_flips_direction) {
    vstest::SimHarness sim("[veloscroll]\nINVERT = true\n");
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_SIDE);

    auto [hi_total, _coarse] = wheelTotals(sim.ui()->writes(), ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_GT(hi_total, 0);  // ...now scrolls up (positive)
}

TEST_F(DaemonTest, up_motion_emits_positive_wheel) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, -480);  // hand above the start point
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_SIDE);

    auto [hi_total, _coarse] = wheelTotals(sim.ui()->writes(), ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_GT(hi_total, 0);
}

// ---------------- horizontal axis ----------------

TEST_F(DaemonTest, h_mode_rel_x_emits_positive_hwheel) {
    vstest::SimHarness sim("[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\n");
    press(sim, ecode::BTN_EXTRA);  // SCROLL_BTN_H press -> mode "h"
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 480);  // right-movement while held in h-mode
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_EXTRA);

    DaemonState st = readState();
    EXPECT_EQ(st.mode, "h");
    EXPECT_FALSE(st.held_v);  // state persists after release until the next press
    auto [hi_total, coarse_total] = wheelTotals(sim.ui()->writes(), ecode::REL_HWHEEL_HI_RES, ecode::REL_HWHEEL);
    EXPECT_GT(hi_total, 0);  // hand right -> positive REL_HWHEEL
    int64_t acc;
    {
        std::lock_guard<std::mutex> lk(g.lock);
        acc = g.acc_notch;
    }
    EXPECT_EQ(coarse_total * 120 + acc, hi_total);
    EXPECT_LT(std::abs(acc), 120);
}

TEST_F(DaemonTest, vertical_h_mode_accumulates_rel_y_and_emits_vertical_wheel) {
    vstest::SimHarness sim("[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nVERTICAL_H = true\n");
    press(sim, ecode::BTN_EXTRA);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // VERTICAL_H: h-mode measures up/down movement
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_EXTRA);

    DaemonState st = readState();
    EXPECT_EQ(st.mode, "h");
    EXPECT_DOUBLE_EQ(st.h_offset, 480);  // REL_Y accumulated into h_offset
    auto writes = sim.ui()->writes();
    auto [hi_total, _coarse] = wheelTotals(writes, ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_LT(hi_total, 0);  // ...output follows the vertical convention (down-movement scrolls down)
    for (auto& w : writes) {
        bool hwheel = !w.is_event && w.type == ecode::EV_REL && (w.code == ecode::REL_HWHEEL || w.code == ecode::REL_HWHEEL_HI_RES);
        EXPECT_FALSE(hwheel);  // ...on vertical wheel codes, never horizontal
    }
}

// ---------------- event handling rules ----------------

TEST_F(DaemonTest, free_events_pass_through_held_rels_and_wheel_are_swallowed) {
    vstest::SimHarness sim;
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 1);  // not held -> passes through to the virtual mouse
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 0);  // ...and release it
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 5);  // held v-mode: REL_X swallowed (cursor frozen)
    sim.dev()->push(ecode::EV_REL, ecode::REL_WHEEL_HI_RES, 3);  // ...and wheel while held is dropped
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    release(sim, ecode::BTN_SIDE);

    // released: every event type passes through again — all four wheel codes included
    sim.dev()->push(ecode::EV_REL, ecode::REL_WHEEL, 1);
    sim.dev()->push(ecode::EV_REL, ecode::REL_WHEEL_HI_RES, -2);
    sim.dev()->push(ecode::EV_REL, ecode::REL_HWHEEL, 3);
    sim.dev()->push(ecode::EV_REL, ecode::REL_HWHEEL_HI_RES, -4);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    EXPECT_EQ(sim.ui()->writes(), (std::vector<UiWrite>{
        {ecode::EV_KEY, ecode::BTN_LEFT, 1, true},
        {ecode::EV_KEY, ecode::BTN_LEFT, 0, true},
        {ecode::EV_REL, ecode::REL_WHEEL, 1, true},
        {ecode::EV_REL, ecode::REL_WHEEL_HI_RES, -2, true},
        {ecode::EV_REL, ecode::REL_HWHEEL, 3, true},
        {ecode::EV_REL, ecode::REL_HWHEEL_HI_RES, -4, true},
    }));
}

TEST_F(DaemonTest, bypass_key_edges_never_reach_the_os) {
    vstest::SimHarness sim("[veloscroll]\nDISABLED_BTN = BTN_TASK\n");
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // bypass key press latches ON (consumed)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 2);  // key repeat while latched: still consumed
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 1);  // press again latches OFF (consumed)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    press(sim, ecode::BTN_SIDE);  // normal hold works once unlatched
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_TASK, 2);  // repeat while held: still consumed in both states
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    release(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 1);  // ...while other buttons pass through untouched
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    EXPECT_EQ(sim.ui()->writes(), (std::vector<UiWrite>{{ecode::EV_KEY, ecode::BTN_LEFT, 1, true}}));
}

TEST_F(DaemonTest, release_stops_emitting_permanently) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    release(sim, ecode::BTN_SIDE);

    int n = (int)sim.ui()->writes().size();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));  // ~50 more ticks: no new writes may appear
    EXPECT_EQ((int)sim.ui()->writes().size(), n);
}

TEST_F(DaemonTest, startup_output_reports_config_overrides) {
    vstest::SimHarness sim("[veloscroll]\nCURVE = 0.6\nINVERT = true\n");
    EXPECT_NE(sim.startupOut().find("config loaded from"), std::string::npos);
    EXPECT_NE(sim.startupOut().find("(2 override(s))"), std::string::npos);
}

TEST_F(DaemonTest, grab_line_and_virtual_device_identity) {
    vstest::StdoutCapture outer;  // captures run()'s grab line (printed by the run thread after startup)
    vstest::SimHarness sim;
    EXPECT_NE(sim.ui(), nullptr);  // run() created the virtual mouse before yielding
    EXPECT_EQ(sim.ui()->name(), "veloscroll-mouse");  // VIRTUAL_NAME advertised
    std::string out = outer.get();
    EXPECT_NE(out.find("grabbed sim://mouse Fallback Sim Mouse"), std::string::npos);
    EXPECT_NE(out.find("virtual mouse now advertises 0x1234:0x5678"), std::string::npos);
}

// ---------------- left-button drag-select (BTN_LEFT held during a session) ----------------

TEST_F(DaemonTest, drag_forwards_motion_and_pauses_velocity) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 9999);  // clamps to FULL=4000 -> steady max-rate emission
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 1);  // left down mid-session: velocity output pauses
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // residual rate decays away
    int n = (int)sim.ui()->writes().size();

    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 7);  // cursor follows the hand: REL events pass through
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, -9);  // ...in both axes (not accumulated into offset)
    sim.dev()->push(ecode::EV_REL, ecode::REL_WHEEL_HI_RES, 2);  // ...and physical wheel passes through too
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // velocity output stays paused

    release(sim, ecode::BTN_SIDE);  // session ends; frozen accumulators persist for inspection
    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_DOUBLE_EQ(g.offset, g.FULL);  // REL movement during drag never accumulated
    }

    auto writes = sim.ui()->writes();
    std::vector<UiWrite> tail(writes.begin() + n, writes.end());
    EXPECT_EQ(tail, (std::vector<UiWrite>{
        {ecode::EV_REL, ecode::REL_X, 7, true},
        {ecode::EV_REL, ecode::REL_Y, -9, true},
        {ecode::EV_REL, ecode::REL_WHEEL_HI_RES, 2, true},
    }));
}

TEST_F(DaemonTest, left_release_resumes_from_fresh_origin) {
    vstest::SimHarness sim;
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 9999);  // clamps to FULL=4000 -> steady max-rate emission
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 1);  // drag: cursor moves (passthrough), offset frozen at FULL
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, -24);  // ...velocity output paused
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 0);  // left release -> fresh origin (offset = h_offset = 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    int n = (int)sim.ui()->writes().size();

    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 16);  // normal hold mode again: swallowed for velocity math
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 8);  // total 24 counts < 32-count deadzone -> stays silent
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    auto writes = sim.ui()->writes();
    std::vector<UiWrite> tail(writes.begin() + n, writes.end());
    EXPECT_TRUE(tail.empty());  // nothing new after the release
}

TEST_F(DaemonTest, left_down_before_side_press_arms_drag_mode) {
    vstest::SimHarness sim;
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 1);  // free left press passes through (no session yet)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    press(sim, ecode::BTN_SIDE);  // session starts already in drag mode
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 12);  // ...movement is forwarded to the virtual cursor
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, -6);  // ...in both axes (never accumulated)
    std::this_thread::sleep_for(std::chrono::milliseconds(350));  // ...and no velocity output ever happens

    EXPECT_EQ(sim.ui()->writes(), (std::vector<UiWrite>{
        {ecode::EV_KEY, ecode::BTN_LEFT, 1, true},
        {ecode::EV_REL, ecode::REL_X, 12, true},
        {ecode::EV_REL, ecode::REL_Y, -6, true},
    }));
}

TEST_F(DaemonTest, left_release_keeps_distance_when_reset_disabled) {
    vstest::SimHarness sim("[veloscroll]\nLEFT_CLICK_RESET = false\n");
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 9999);  // clamps to FULL=4000 -> steady max-rate emission
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 1);  // drag: cursor moves (passthrough), offset frozen at FULL
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, -24);  // ...velocity output paused
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_LEFT, 0);  // left release -> distance kept (offset stays at FULL)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    int n = (int)sim.ui()->writes().size();

    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 16);  // normal hold mode again: swallowed for velocity math
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 8);  // offset still sits at FULL -> emits at max rate
    std::this_thread::sleep_for(std::chrono::milliseconds(350));

    auto writes = sim.ui()->writes();
    std::vector<UiWrite> tail(writes.begin() + n, writes.end());
    auto [hi_total, _coarse] = wheelTotals(tail, ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_LT(hi_total, 0);  // scrolling continued at its old (max) speed after the left release
}

// ---------------- INVERT_H (horizontal variant of INVERT) ----------------

TEST_F(DaemonTest, invert_h_falls_back_to_vertical_invert) {
    vstest::SimHarness sim("[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nINVERT = true\n");
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // down-movement in v-mode
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_SIDE);

    int n = (int)sim.ui()->writes().size();
    auto [hi_total, _coarse] = wheelTotals(sim.ui()->writes(), ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_GT(hi_total, 0);  // ...inverted to scroll up (INVERT applies)

    press(sim, ecode::BTN_EXTRA);  // h-mode inherits the same inversion via the fallback
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 480);  // right-movement would normally emit positive REL_HWHEEL
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_EXTRA);

    auto writes = sim.ui()->writes();
    std::vector<UiWrite> tail(writes.begin() + n, writes.end());
    auto [h_hi, _h_coarse] = wheelTotals(tail, ecode::REL_HWHEEL_HI_RES, ecode::REL_HWHEEL);
    EXPECT_LT(h_hi, 0);  // ...but INVERT (via the fallback) flips it negative
}

TEST_F(DaemonTest, invert_h_overrides_vertical) {
    vstest::SimHarness sim("[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nINVERT_H = true\n");
    press(sim, ecode::BTN_SIDE);
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // down-movement in v-mode
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_SIDE);

    int n = (int)sim.ui()->writes().size();
    auto [hi_total, _coarse] = wheelTotals(sim.ui()->writes(), ecode::REL_WHEEL_HI_RES, ecode::REL_WHEEL);
    EXPECT_LT(hi_total, 0);  // ...scrolls down as usual (INVERT_H does not touch the vertical axis)

    press(sim, ecode::BTN_EXTRA);  // h-mode is inverted by INVERT_H
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 480);  // right-movement would normally emit positive REL_HWHEEL
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    release(sim, ecode::BTN_EXTRA);

    auto writes = sim.ui()->writes();
    std::vector<UiWrite> tail(writes.begin() + n, writes.end());
    auto [h_hi, _h_coarse] = wheelTotals(tail, ecode::REL_HWHEEL_HI_RES, ecode::REL_HWHEEL);
    EXPECT_LT(h_hi, 0);  // ...flipped negative by INVERT_H alone
}
