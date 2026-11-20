// Integration tier: toggle (latched) scroll mode, per-axis TOGGLE_SCROLL_H fallback/override,
// LIFO dual-button state machine — port of test_daemon_toggle_dualaxis.py.
#include "testutil.h"

#include <algorithm>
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
void settledIdle(vstest::SimHarness& sim) {
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return !g.held;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
}
const char* TOGGLE_INI = "[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nTOGGLE_SCROLL = true\n";
const char* SLOW_TICK_TOGGLE_INI = "[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nTOGGLE_SCROLL = true\nTICK = 0.02\n";
const char* HOLD_DUAL_INI = "[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nTICK = 0.02\n";
}  // namespace

TEST_F(DaemonTest, toggle_latch_release_edge_and_repeat_are_noop) {
    vstest::SimHarness sim(TOGGLE_INI);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // tap -> engage (latched)
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_v;
    });

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // release edge while latched: no-op
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    DaemonState st = readState();
    EXPECT_TRUE(st.held_v);
    EXPECT_TRUE(st.held);

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 2);  // key repeat while latched: no-op
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_TRUE(readState().held_v);

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // tap again -> disengage
    settledIdle(sim);

    EXPECT_TRUE(sim.ui()->writes().empty());  // no motion was ever pushed: nothing emitted or passed through
}

TEST_F(DaemonTest, toggle_h_falls_back_to_vertical_toggle_value) {
    vstest::SimHarness sim(TOGGLE_INI);  // TOGGLE_SCROLL_H unset -> h-axis uses the vertical toggle value
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // tap -> engage h-axis latched
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_h;
    });
    DaemonState st = readState();
    EXPECT_EQ(st.mode, "h");
    EXPECT_FALSE(st.held_v);

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 0);  // release edge ignored while latched
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    EXPECT_TRUE(readState().held_h);

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // tap again -> disengage
    settledIdle(sim);

    EXPECT_TRUE(sim.ui()->writes().empty());
}

TEST_F(DaemonTest, toggle_h_explicit_override_leaves_v_axis_in_hold_mode) {
    vstest::SimHarness sim("[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\nTOGGLE_SCROLL = false\nTOGGLE_SCROLL_H = true\n");
    // v-axis: plain hold mode — release ends the session
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_v;
    });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // motion while held in v-mode -> emits happen
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // release -> session over (hold mode honors release edges)
    settledIdle(sim);

    // h-axis: toggle mode — latches across a release edge
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_h;
    });
    EXPECT_EQ(readState().mode, "h");
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 0);  // release edge ignored while latched
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    EXPECT_TRUE(readState().held_h);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // tap again -> disengage
    settledIdle(sim);

    auto writes = sim.ui()->writes();
    bool v_emitted = false, h_emitted = false;
    for (auto& w : writes) {
        if (!w.is_event && w.type == ecode::EV_REL) {
            if (w.code == ecode::REL_WHEEL_HI_RES) v_emitted = true;
            if (w.code == ecode::REL_HWHEEL || w.code == ecode::REL_HWHEEL_HI_RES) h_emitted = true;
        }
    }
    EXPECT_TRUE(v_emitted);  // v-mode emits happened on vertical wheel codes
    EXPECT_FALSE(h_emitted);  // nothing horizontal was ever emitted
}

TEST_F(DaemonTest, d3_releasing_h_while_v_still_held_reactivates_v_fresh) {
    vstest::SimHarness sim(HOLD_DUAL_INI);  // both axes hold-mode; TICK=20ms keeps emission slow
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // v active (LIFO bottom of stack)
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_v;
    });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 100);  // v accumulates and emits
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // h active on top; press zeroes both accumulators
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.mode == "h";
    });
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 50);  // h emits its own notches
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 0);  // release h while v is still held down
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.mode == "v" && !g.held_h;
    });
    DaemonState st = readState();  // D3 reactivated v fresh: nothing carried over from the h session
    EXPECT_TRUE(st.held_v);
    EXPECT_DOUBLE_EQ(st.offset, 0);
    EXPECT_DOUBLE_EQ(st.h_offset, 0);
    EXPECT_EQ(st.acc_notch, 0);

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 0);  // release v -> fully idle
    settledIdle(sim);
}

TEST_F(DaemonTest, d5_toggle_engage_resets_accumulators) {
    vstest::SimHarness sim(SLOW_TICK_TOGGLE_INI);
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // engage v with zero motion
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_v;
    });
    DaemonState st = readState();
    EXPECT_DOUBLE_EQ(st.offset, 0);
    EXPECT_DOUBLE_EQ(st.h_offset, 0);
    EXPECT_EQ(st.acc_notch, 0);

    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 480);  // dirty the accumulators with real emitting
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    bool any_emit = false;
    for (auto& w : sim.ui()->writes())
        if (!w.is_event) any_emit = true;
    EXPECT_TRUE(any_emit);  // sanity: emits actually happened

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // tap -> disengage
    settledIdle(sim);

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // tap again -> re-engage
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_v;
    });
    DaemonState st2 = readState();
    EXPECT_EQ(st2.acc_notch, 0);
    EXPECT_DOUBLE_EQ(st2.offset, 0);  // D5: never carry partial notches across sessions
}

TEST_F(DaemonTest, axis_switch_rate_ramps_from_zero) {
    vstest::SimHarness sim("[veloscroll]\nSCROLL_BTN_H = BTN_EXTRA\n");  // default TICK=4ms
    sim.dev()->push(ecode::EV_KEY, ecode::BTN_SIDE, 1);  // v-axis to full scale
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.held_v;
    });
    sim.dev()->push(ecode::EV_REL, ecode::REL_Y, 4000);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    int h_writes_before = 0;
    for (auto& w : sim.ui()->writes())
        if (!w.is_event && w.code == ecode::REL_HWHEEL_HI_RES) h_writes_before++;
    EXPECT_EQ(h_writes_before, 0);  // v-mode never emits horizontal codes

    sim.dev()->push(ecode::EV_KEY, ecode::BTN_EXTRA, 1);  // press h: D5 resets the smoothed rate to zero
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.mode == "h";
    });
    sim.dev()->push(ecode::EV_REL, ecode::REL_X, 4000);  // full-scale right-movement; output ramps back up

    auto hEmits = [&]() {
        std::vector<int> out;
        for (auto& w : sim.ui()->writes())
            if (!w.is_event && w.code == ecode::REL_HWHEEL_HI_RES) out.push_back(w.value);
        return out;
    };
    vstest::waitUntil([&]() { return hEmits().size() >= 6; }, 1.0);
    auto emits = hEmits();

    EXPECT_LE(std::abs(emits[0]), 50);  // first emit after the reset is one smoothing step from zero
    int maxv = 0;
    for (size_t i = 1; i < emits.size(); i++) maxv = std::max(maxv, std::abs(emits[i]));
    EXPECT_GE(maxv, 55);  // a few ticks later the ramp reaches steady state
}
