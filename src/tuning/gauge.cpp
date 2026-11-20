#include "tuning/tuning.h"

#include <cmath>
#include <cstdio>
#include <iostream>

#include "config.h"

namespace veloscroll::tuning {

// --- global helper state ---
std::optional<HoldState> hold_v;
std::optional<HoldState> hold_h;
bool bypass = false;
bool at_line_start = true;
std::mutex print_lock;

std::optional<HoldState>& holdFor(const std::string& axis) { return axis == "h" ? hold_h : hold_v; }

void resetState() {
    hold_v.reset();
    hold_h.reset();
    bypass = false;
    at_line_start = true;
}

namespace {
std::string fmt(double x, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, x);
    return buf;
}
}  // namespace

// Clean display for float-parsed config values: 1600.0 -> "1600", 32.5 -> "32.5",
// 1000/3 -> "333.3333" (not the raw float error).
std::string num(double x) {
    double r = std::round(x);
    if (std::fabs(x - r) < 1e-9) {
        return std::to_string(static_cast<int64_t>(r));
    }
    std::string s = fmt(x, 4);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

// Display-signed distance: negative = below/left of the start point. Raw REL_Y accumulates
// positive when the hand moves BELOW the start (opposite of REL_X's right-positive), so v-mode
// and VERTICAL_H negate; horizontal without VERTICAL_H already matches.
double dispOff(const std::string& axis, double off) {
    if (axis == "h" && !getBool("VERTICAL_H")) return off;
    return -off;
}

// Gauge suffix (leading space included; "" exactly at the start) for a display-signed distance d:
// the physical direction of the hand relative to this hold's start point.
std::string dirLabel(const std::string& axis, double d) {
    if (axis == "h" && !getBool("VERTICAL_H")) {
        if (d > 0) return " (rightwards)";
        if (d < 0) return " (leftwards)";
        return "";
    }
    if (d > 0) return " (upwards)";
    if (d < 0) return " (downwards)";
    return "";
}

// The daemon's exact ramp formula (veloscroll ticker() — source of truth), per-axis effective
// values (each unset horizontal key falls back to the vertical one).
double targetRate(const std::string& axis, double dist) {
    double dz, full, min_r, max_r, curve;
    if (axis == "h") {
        dz = g.DEADZONE_H;
        full = g.FULL_H;
        min_r = effDouble("MIN_RATE_H", "MIN_RATE");
        max_r = effDouble("MAX_RATE_H", "MAX_RATE");
        curve = effDouble("CURVE_H", "CURVE");
    } else {
        dz = g.DEADZONE;
        full = g.FULL;
        min_r = getDouble("MIN_RATE");
        max_r = getDouble("MAX_RATE");
        curve = getDouble("CURVE");
    }
    if (dist <= dz) return 0.0;
    double frac = std::min(1.0, (dist - dz) / (full - dz));
    return min_r + (max_r - min_r) * std::pow(frac, curve);
}

// Discrete stdout line; first replaces an in-place gauge with a newline. Safe from any thread.
void line(const std::string& msg) {
    std::lock_guard<std::mutex> lk(print_lock);
    if (!at_line_start) std::cout << "\n";
    if (!msg.empty()) std::cout << msg << "\n";
    std::cout.flush();
    at_line_start = true;
}

// In-place gauge line (\r, no newline).
void gauge(const std::string& text) {
    std::lock_guard<std::mutex> lk(print_lock);
    std::cout << "\r" << text;
    std::cout.flush();
    at_line_start = false;
}

}  // namespace veloscroll::tuning
