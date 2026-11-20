// Unit tier: veloscroll-tuning-helper measurement logic (targetRate, milestones, gauge, release
// summary). Port of tests/test_tuning_helper_units.py. The helper's onMove/endHold are pure
// functions of the daemon globals + per-hold state, so they are driven directly without any
// device. Display convention: raw REL_Y accumulates positive when the hand moves BELOW the start
// point, so v-mode (and VERTICAL_H) negates it — milestone/gauge lines show negative inches and
// negative counts for downward motion.

#include <cmath>
#include <initializer_list>
#include <regex>
#include <string>
#include <vector>

#include "tuning_test.h"

namespace vt = veloscroll::tuning;
using veloscroll::Value;
using veloscroll::v_double;
using veloscroll::v_bool;

namespace {

// A needle is either a literal substring or a regex (port of the _ordered helper's str/Pattern mix).
struct Needle {
    std::string str;
    std::regex re;
    bool isRe = false;
    Needle(const char* s) : str(s) {}
    Needle(const std::string& s) : str(s) {}
    Needle(const std::regex& r) : re(r), isRe(true) {}
};

// Assert each needle appears in `out`, strictly after the previous one.
void ordered(const std::string& out, std::initializer_list<Needle> needles) {
    size_t start = 0;  // search from out[start]
    for (const auto& n : needles) {
        if (n.isRe) {
            std::string rest = out.substr(start);
            std::smatch m;
            if (!std::regex_search(rest, m, n.re)) {
                ADD_FAILURE() << "pattern not found after position " << start << " in:\n" << out;
                return;
            }
            start += m.position(0) + m.length(0);  // exclusive end
        } else {
            size_t pos = out.find(n.str, start);
            if (pos == std::string::npos) {
                ADD_FAILURE() << "needle not found after position " << start << " in:\n" << out;
                return;
            }
            start = pos + 1;
        }
    }
}

}  // namespace

// ---------------- num / display sign helpers ----------------

class NumTest : public vstest::tuning::TuningTest {};

struct NumCase {
    double x;
    std::string want;
};
const std::vector<NumCase> kNumCases = {
    {1600.0, "1600"},   // whole-valued float renders without decimals
    {4000.0, "4000"},
    {32.5, "32.5"},
    {1000.0 / 3.0, "333.3333"},  // non-whole float: 4 decimal places
    {480.0, "480"},              // whole-valued
    {-480.0, "-480"},            // display-signed distances are negative -> counts print signed too
};
TEST_F(NumTest, num) {
    for (const auto& c : kNumCases) EXPECT_EQ(vt::num(c.x), c.want);
}

class DispOffTest : public vstest::tuning::TuningTest {};
struct DispOffCase {
    std::string axis;
    bool vh;
    double off;
    double want;
};
const std::vector<DispOffCase> kDispOffCases = {
    {"v", false, 480, -480},  // v-mode negates (below-start is negative)
    {"v", true, 480, -480},
    {"h", false, 480, 480},    // horizontal without VERTICAL_H: right-positive as-is
    {"h", true, 480, -480},    // VERTICAL_H measures up/down -> same sign convention as v-mode
};
TEST_F(DispOffTest, dispOff) {
    for (const auto& c : kDispOffCases) {
        veloscroll::g.values["VERTICAL_H"] = v_bool(c.vh);
        EXPECT_EQ(vt::dispOff(c.axis, c.off), c.want);
    }
}

class DirLabelTest : public vstest::tuning::TuningTest {};
struct DirLabelCase {
    std::string axis;
    bool vh;
    double d;
    std::string want;
};
const std::vector<DirLabelCase> kDirLabelCases = {
    {"h", false, 5, " (rightwards)"}, {"h", false, -5, " (leftwards)"}, {"h", false, 0, ""},
    {"v", false, 5, " (upwards)"},    {"v", false, -5, " (downwards)"},   {"v", false, 0, ""},
    {"h", true, 5, " (upwards)"},     {"h", true, -5, " (downwards)"},
};
TEST_F(DirLabelTest, dirLabel) {
    for (const auto& c : kDirLabelCases) {
        veloscroll::g.values["VERTICAL_H"] = v_bool(c.vh);
        EXPECT_EQ(vt::dirLabel(c.axis, c.d), c.want);
    }
}

// ---------------- targetRate (the daemon's exact ramp formula) ----------------

class TargetRateTest : public vstest::tuning::TuningTest {};

TEST_F(TargetRateTest, zeroInsideDeadzone) {
    EXPECT_DOUBLE_EQ(vt::targetRate("v", 0), 0.0);
    EXPECT_DOUBLE_EQ(vt::targetRate("v", veloscroll::g.DEADZONE), 0.0);  // dist <= dz -> still zero
}

TEST_F(TargetRateTest, fullEqualsMaxRateExactly) {
    EXPECT_DOUBLE_EQ(vt::targetRate("v", veloscroll::g.FULL), veloscroll::getDouble("MAX_RATE"));
    EXPECT_DOUBLE_EQ(vt::targetRate("v", veloscroll::g.FULL + 999), veloscroll::getDouble("MAX_RATE"));
}

TEST_F(TargetRateTest, monotonicInDistance) {
    double prev = -1.0;
    for (int dist = (int)veloscroll::g.DEADZONE + 1; dist <= (int)veloscroll::g.FULL; dist += 97) {
        double r = vt::targetRate("v", dist);
        EXPECT_GE(r, prev);
        prev = r;
    }
}

TEST_F(TargetRateTest, hFallsBackToVerticalWhenUnset) {
    for (double dist : {40.0, 500.0, 2000.0, (double)(int)veloscroll::g.FULL}) {
        EXPECT_NEAR(vt::targetRate("h", dist), vt::targetRate("v", dist), 1e-9);
    }
}

TEST_F(TargetRateTest, hUsesExplicitHValuesAndDerivedCounts) {
    auto values = veloscroll::defaults();
    values["DEADZONE_IN_H"] = v_double(0.1);
    values["FULL_IN_H"] = v_double(2.5);
    values["MIN_RATE_H"] = v_double(10.0);
    values["MAX_RATE_H"] = v_double(50.0);
    values["CURVE_H"] = v_double(2.0);
    veloscroll::applyValues(values);

    EXPECT_NEAR(veloscroll::g.DEADZONE_H, 0.1 * 1600, 1e-9);  // derived count = inches * DPI
    EXPECT_DOUBLE_EQ(vt::targetRate("h", veloscroll::g.DEADZONE_H), 0.0);
    EXPECT_GT(vt::targetRate("h", (int)veloscroll::g.DEADZONE_H + 1), 0.0);
    EXPECT_NEAR(vt::targetRate("h", veloscroll::g.FULL_H), 50.0, 1e-9);

    double dist = (int)(veloscroll::g.DEADZONE_H + (veloscroll::g.FULL_H - veloscroll::g.DEADZONE_H) / 2);
    double r_h = vt::targetRate("h", dist);
    EXPECT_NE(r_h, vt::targetRate("v", dist));  // different rates/curve -> different ramp
}

// ---------------- milestone lines + gauge (v-mode, defaults: DEADZONE=32 counts, FULL=4000 @ DPI 1600) ----------------

class MilestoneTest : public vstest::tuning::TuningTest {};

TEST_F(MilestoneTest, vModeMilestonesGaugeAndRelease) {
    vstest::StdoutCapture cap;
    vt::beginHold("v");
    for (double off : {480.0, 16.0, 4000.0, 3200.0})  // down, back inside, clamp at full, pull back
        vt::onMove("v", off);
    vt::endHold("v");
    std::string out = cap.get();

    ordered(out,
            {"[v] deadzone passed at -0.30 in (-480 counts)",
             std::regex("\\[v\\] -0\\.30 in from start \\(-480 counts\\) \\| target \\d+ notches/s "
                        "\\(downwards\\)"),
             "\n[v] deadzone re-entered at -0.01 in (-16 counts)",  // line prefixes a newline
             std::regex("\\[v\\] -0\\.01 in from start \\(-16 counts\\) \\| target 0 notches/s "
                        "\\(downwards\\)"),
             "[v] deadzone passed at -2.50 in (-4000 counts)",      // leaving the deadzone again...
             "[v] max-rate reached at -2.50 in (-4000 counts) — further movement clamps here",
             std::regex("\\[v\\] -2\\.50 in from start \\(-4000 counts\\) \\| target 130 notches/s "
                        "\\(downwards\\)"),
             "[v] max-rate exited at -2.00 in (-3200 counts) — clamping lifted",
             std::regex("\\[v\\] released after \\d+\\.\\d s — peak -2\\.5 in \\(-4000 counts\\), "
                        "deadzone crossed, max-rate reached")});
}

TEST_F(MilestoneTest, hModeRightwardsWithoutVerticalH) {
    vstest::StdoutCapture cap;
    vt::beginHold("h");
    vt::onMove("h", 480.0);  // right-positive REL_X: display sign stays positive
    std::string out = cap.get();
    ordered(out,
            {"[h] deadzone passed at 0.30 in (480 counts)",
             std::regex("\\[h\\] 0\\.30 in from start \\(480 counts\\) \\| target \\d+ notches/s "
                        "\\(rightwards\\)")});
}

TEST_F(MilestoneTest, hModeDownwardsWithVerticalH) {
    veloscroll::g.values["VERTICAL_H"] = v_bool(true);
    vstest::StdoutCapture cap;
    vt::beginHold("h");
    vt::onMove("h", 480.0);  // REL_Y down-movement while held in H-mode: same convention as v-mode
    std::string out = cap.get();
    ordered(out,
            {"[h] deadzone passed at -0.30 in (-480 counts)",
             std::regex("\\[h\\] -0\\.30 in from start \\(-480 counts\\) \\| target \\d+ notches/s "
                        "\\(downwards\\)")});
}

TEST_F(MilestoneTest, releaseSummarySmallMotionNoCrossings) {
    vstest::StdoutCapture cap;
    vt::beginHold("v");
    vt::onMove("v", 10.0);  // stays inside the deadzone
    vt::endHold("v");
    std::string out = cap.get();
    ordered(out,
            {std::regex("\\[v\\] released after \\d+\\.\\d s — peak -?0\\.0 in \\(-10 counts\\), "
                        "deadzone not crossed, max-rate not reached")});
}

TEST_F(MilestoneTest, releaseSummaryNoMotion) {
    vstest::StdoutCapture cap;
    vt::beginHold("v");
    vt::endHold("v");
    std::string out = cap.get();
    ordered(out,
            {std::regex("\\[v\\] released after \\d+\\.\\d s — peak 0\\.0 in \\(0 counts\\), "
                        "deadzone not crossed, max-rate not reached")});
}

TEST_F(MilestoneTest, endHoldClearsStateAndMakesOnMoveANoop) {
    vt::beginHold("v");
    vt::endHold("v");
    EXPECT_FALSE(vt::hold_v.has_value());
    vstest::StdoutCapture cap;
    vt::onMove("v", 480.0);  // session reset externally -> nothing measured, nothing printed
    EXPECT_EQ(cap.get(), "");
}

// ---------------- line / gauge raw mechanics ----------------

TEST_F(MilestoneTest, lineGaugeRawMechanics) {
    vt::resetState();
    vstest::StdoutCapture cap;
    vt::line("a");
    EXPECT_EQ(cap.get(), "a\n");  // fresh line start: no leading newline

    vt::gauge("g1");
    vt::line("b");
    vt::gauge("g2");
    std::string out = cap.get();
    EXPECT_EQ(out, "\rg1\nb\n\rg2");  // gauge is \r-in-place; line replaces it with a newline first
}
