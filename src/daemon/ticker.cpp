#include "daemon/daemon.h"

#include <cmath>
#include <thread>

namespace veloscroll {

void emitScroll(int hi, bool horizontal) {
    if (!g.ui) return;
    bool enabled = getBool("LATENCY_LOG");
    double t0 = 0;
    if (enabled) t0 = monoNow();
    g.ui->write(ecode::EV_REL, horizontal ? ecode::REL_HWHEEL_HI_RES : ecode::REL_WHEEL_HI_RES, hi);
    g.acc_notch += hi;
    int n = (int)(g.acc_notch / 120);
    if (n) {
        g.ui->write(ecode::EV_REL, horizontal ? ecode::REL_HWHEEL : ecode::REL_WHEEL, n);
        g.acc_notch -= n * 120;
    }
    g.ui->syn();
    if (enabled) {
        double d = monoNow() - t0;
        if (d > g.lat.uinput_max) g.lat.uinput_max = d;
    }
}

void ticker() {
    double acc = 0.0;  // fractional-notch accumulator (local: only the ticker consumes it)
    double next_t = monoNow();
    bool has_prev = false;
    double prev_iter = 0;
    double last_report = next_t;
    while (!g.stop.isSet()) {
        next_t += getDouble("TICK");
        double t0 = monoNow();
        double delay = next_t - t0;
        double late, iter_t;
        if (delay > 0) {
            std::this_thread::sleep_for(std::chrono::duration<double>(delay));
            iter_t = monoNow();
            late = std::max(0.0, iter_t - next_t);
        } else {
            late = -delay;
            next_t = monoNow();
            iter_t = t0;
        }
        {
            std::lock_guard<std::mutex> lk(g.lock);
            if (getBool("LATENCY_LOG") && has_prev) {
                g.lat.periods.push_back(iter_t - prev_iter);
                if (late > 0.0) {
                    g.lat.overruns += 1;
                    if (late > g.lat.overrun_max) g.lat.overrun_max = late;
                }
            }
            prev_iter = iter_t;
            has_prev = true;

            if (getBool("LATENCY_LOG") && iter_t - last_report >= 1.0) {
                auto line = latBuildLine();
                latResetWindows();
                last_report = iter_t;
                if (line.has_value()) log(0, line.value());
            }

            if (!g.held) {
                g.smooth_rate = 0.0;
                acc = 0.0;
                if (getBool("DISTANCE_FILE") && g.dist_held_published) {
                    g.dist_held_published = false;
                    writeDistanceNolock();
                }
                continue;
            }

            if (g.ticker_reset) {
                g.smooth_rate = 0.0;
                acc = 0.0;
                g.ticker_reset = false;
            }
            double off = (g.mode == "h") ? g.h_offset : g.offset;
            double dist = std::abs(off);
            double dz, full, min_r, max_r, curve, smooth;
            if (g.mode == "h") {
                dz = g.DEADZONE_H;
                full = g.FULL_H;
                min_r = effDouble("MIN_RATE_H", "MIN_RATE");
                max_r = effDouble("MAX_RATE_H", "MAX_RATE");
                curve = effDouble("CURVE_H", "CURVE");
                smooth = effDouble("OUT_SMOOTH_H", "OUT_SMOOTH");
            } else {
                dz = g.DEADZONE;
                full = g.FULL;
                min_r = getDouble("MIN_RATE");
                max_r = getDouble("MAX_RATE");
                curve = getDouble("CURVE");
                smooth = getDouble("OUT_SMOOTH");
            }
            double target;
            if (g.btn_left_down)
                target = 0.0;
            else if (dist <= dz)
                target = 0.0;
            else {
                double frac = std::min(1.0, (dist - dz) / (full - dz));
                target = min_r + (max_r - min_r) * std::pow(frac, curve);
            }
            int side = (off > 0) ? 1 : -1;
            bool vertical_axis = (g.mode == "v") || getBool("VERTICAL_H");
            if (vertical_axis)
                target *= -side;
            else
                target *= side;
            bool inv = (g.mode == "h" && !is_none(g.values["INVERT_H"])) ? getBool("INVERT_H") : getBool("INVERT");
            if (inv) target = -target;

            g.smooth_rate += (target - g.smooth_rate) * smooth;
            if (getBool("DISTANCE_FILE")) {
                g.dist_held_published = true;
                writeDistanceNolock();
            }
            if (std::abs(g.smooth_rate) < 0.05 && target == 0.0) {
                g.smooth_rate = 0.0;
                acc = 0.0;
                continue;
            }

            acc += g.smooth_rate * 120 * getDouble("TICK");
            int hi = (int)acc;
            if (hi) {
                acc -= hi;
                if (getBool("LATENCY_LOG") && !g.lat.first_emitted) {
                    double now_e = monoNow();
                    if (g.lat.press_ts.has_value()) g.lat.press_emit.push_back(now_e - g.lat.press_ts.value());
                    if (g.lat.cross_ts.has_value()) g.lat.crossing_emit.push_back(now_e - g.lat.cross_ts.value());
                    g.lat.first_emitted = true;
                }
                emitScroll(hi, (g.mode == "h") && !getBool("VERTICAL_H"));
            }
        }
    }
}

} // namespace veloscroll
