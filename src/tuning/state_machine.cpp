#include "tuning/tuning.h"

#include <poll.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace veloscroll::tuning {

namespace {
std::string fmt2(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", x);
    return buf;
}
std::string fmt1(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f", x);
    return buf;
}
}  // namespace

void beginHold(const std::string& axis) {
    // fresh per-hold measurement state; accumulators were just zeroed by the caller under g.lock
    holdFor(axis) = HoldState{monoNow(), true, false, false, false, 0.0};
}

void onMove(const std::string& axis, double off) {
    auto& h = holdFor(axis);
    if (!h) return;  // session was reset externally (e.g. live button swap) — nothing to measure
    HoldState& info = *h;
    double dist = std::abs(off);
    double d = dispOff(axis, off);  // display-signed; thresholds compare on dist, display follows d
    if (dist > std::abs(info.peak)) info.peak = d;  // peak keeps the direction of the farthest excursion
    double dz = (axis == "h") ? g.DEADZONE_H : g.DEADZONE;
    double full = (axis == "h") ? g.FULL_H : g.FULL;
    double dpi = getDouble("DPI");
    if (info.in_dz) {  // one line per crossing, not just the first of the hold
        if (dist > dz) {  // strictly greater — same crossing metric as the daemon
            info.in_dz = false;
            info.dz_crossed = true;
            line("[" + axis + "] deadzone passed at " + fmt2(d / dpi) + " in (" + num(d) + " counts)");
        }
    } else if (dist <= dz) {  // came back inside after leaving this hold
        info.in_dz = true;
        line("[" + axis + "] deadzone re-entered at " + fmt2(d / dpi) + " in (" + num(d) + " counts)");
    }
    if (!info.at_max) {  // one line per entry into the clamped region, like the deadzone crossings
        if (dist >= full) {  // offset is clamped to +/-FULL, so this fires exactly when clamping kicks in
            info.at_max = true;
            info.max_reached = true;
            line("[" + axis + "] max-rate reached at " + fmt2(d / dpi) + " in (" + num(d) +
                 " counts) — further movement clamps here");
        }
    } else if (dist < full) {  // pulled back below the clamp -> a later re-entry prints again
        info.at_max = false;
        line("[" + axis + "] max-rate exited at " + fmt2(d / dpi) + " in (" + num(d) +
             " counts) — clamping lifted");
    }
    int rate = (int)std::llround(targetRate(axis, dist));  // 0 inside the deadzone
    gauge("[" + axis + "] " + fmt2(d / dpi) + " in from start (" + num(d) + " counts) | target " +
          std::to_string(rate) + " notches/s" + dirLabel(axis, d));
}

void endHold(const std::string& axis) {
    auto& h = holdFor(axis);
    if (!h) return;
    HoldState info = *h;
    h.reset();
    double elapsed = monoNow() - info.press_ts;
    double peak = info.peak;
    double dpi = getDouble("DPI");
    std::string dz_part = info.dz_crossed ? "deadzone crossed" : "deadzone not crossed";
    std::string max_part = info.max_reached ? "max-rate reached" : "max-rate not reached";
    line("[" + axis + "] released after " + fmt1(elapsed) + " s — peak " + fmt1(peak / dpi) +
         " in (" + num(peak) + " counts), " + dz_part + ", " + max_part);
}

bool processEvent(const InputEvent& ev, const std::shared_ptr<IUInput>& ui) {
    // Caller holds g.lock.
    int disabledBtn = is_none(g.values["DISABLED_BTN"]) ? -1 : (int)as_int(g.values["DISABLED_BTN"]);
    int scrollBtn = (int)as_int(g.values["SCROLL_BTN"]);
    int scrollBtnH = is_none(g.values["SCROLL_BTN_H"]) ? -1 : (int)as_int(g.values["SCROLL_BTN_H"]);

    // [scroll-bypass] a DISABLED_BTN press edge toggles the latch; every edge of this key is
    // consumed in both states. While ON, scroll buttons pass through and no hold can engage.
    if (ev.type == ecode::EV_KEY && ev.code == disabledBtn) {
        if (ev.value == 1) {
            bypass = !bypass;
            if (bypass) {  // drop any active session fresh — same reset as the daemon's latch-on path
                g.held = false;
                g.held_v = g.held_h = false;
                g.offset = g.h_offset = 0;
                hold_v.reset();
                hold_h.reset();
            }
            line(std::string("[bypass] latched ") + (bypass ? "on" : "off"));
        }
        return true;
    }

    if (ev.type == ecode::EV_KEY && !bypass && (ev.code == scrollBtn || ev.code == scrollBtnH)) {
        bool is_h = (ev.code == scrollBtnH);
        std::string axis = is_h ? "h" : "v";
        std::string name = btnNameByCode(ev.code);
        std::string label = name.empty() ? std::to_string(ev.code) : name + " / " + std::to_string(ev.code);
        if (ev.value == 1) {  // press -> this button becomes the active axis (LIFO), fresh hold
            if (is_h) g.held_h = true; else g.held_v = true;
            g.held = true;
            g.mode = axis;
            g.offset = g.h_offset = 0;
            beginHold(axis);
            line("[" + axis + "] scroll button pressed (" + label + ")");
        } else if (ev.value == 0) {  // release (key auto-repeats, value 2, are no-ops — same as the daemon)
            if (is_h) g.held_h = false; else g.held_v = false;
            if (!(g.held_v || g.held_h)) {
                g.held = false;
                endHold(axis);
            } else {  // other button still down -> reactivate it fresh (D3, same as the daemon)
                axis = g.held_v ? "v" : "h";
                g.mode = axis;
                g.offset = g.h_offset = 0;
                beginHold(axis);
            }
        }
        return true;
    }

    if (g.held && ev.type == ecode::EV_REL && (ev.code == ecode::REL_X || ev.code == ecode::REL_Y)) {
        if (g.mode == "v" && ev.code == ecode::REL_Y) {
            g.offset = std::max(-g.FULL, std::min(g.FULL, g.offset + ev.value));
            onMove("v", g.offset);
        } else if (g.mode == "h" && ev.code == (getBool("VERTICAL_H") ? ecode::REL_Y : ecode::REL_X)) {
            g.h_offset = std::max(-g.FULL_H, std::min(g.FULL_H, g.h_offset + ev.value));
            onMove("h", g.h_offset);
        }
        return true;  // every held REL_X/REL_Y is swallowed — the cursor stays put
    }

    if (g.held && ev.type == ecode::EV_REL &&
        (ev.code == ecode::REL_WHEEL || ev.code == ecode::REL_WHEEL_HI_RES ||
         ev.code == ecode::REL_HWHEEL || ev.code == ecode::REL_HWHEEL_HI_RES)) {
        return true;  // wheel while held is swallowed; no scroll of any kind is ever emitted
    }

    // everything else passes through to the OS via the temporary virtual mouse
    try {
        ui->writeEvent(ev);
    } catch (const std::exception&) {
    }
    return false;
}

void reader(const std::string& path, const std::shared_ptr<IInputDevice>& dev,
            const std::shared_ptr<IUInput>& ui, StopEvent* stop) {
    try {
        while (!stop->isSet()) {
            int fd = dev->fileno();
            if (fd < 0) continue;
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int r = ::poll(&pfd, 1, 100);  // instant wake on any event; bounded wait -> prompt Ctrl-C
            if (r < 0) continue;
            if (r == 0) continue;  // timeout: an idle device wakes within ~0.1 s
            while (true) {
                auto opt = dev->readOne();
                if (!opt) break;
                InputEvent ev = *opt;
                std::lock_guard<std::mutex> lk(g.lock);  // whole event under the lock (same as run())
                processEvent(ev, ui);
            }
        }
    } catch (const std::exception& exc) {
        if (!stop->isSet()) line("lost device " + path + ": " + exc.what());
    }
}

}  // namespace veloscroll::tuning
