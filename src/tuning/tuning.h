#ifndef VELOSCROLL_TUNING_H
#define VELOSCROLL_TUNING_H

// The veloscroll-tuning-helper: a terminal aid for setting DEADZONE_IN / FULL_IN (+ _H) from real
// hand movement, and sanity-checking DPI / MAX_RATE / MIN_RATE / CURVE. The C++ port of
// helpers/veloscroll_tuning_helper.py. This header declares the measurement core (the unit-tested
// part); the per-device reader, reload poller, and entry point live in the .cpp files.

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "config.h"

namespace veloscroll::tuning {

// Per-hold measurement state (port of the _hold[axis] dict).
struct HoldState {
    double press_ts = 0;
    bool in_dz = true;
    bool dz_crossed = false;
    bool at_max = false;
    bool max_reached = false;
    double peak = 0;
};

// Global helper state (port of the module-level _hold / _bypass / _at_line_start).
extern std::optional<HoldState> hold_v;
extern std::optional<HoldState> hold_h;
extern bool bypass;
extern bool at_line_start;
extern std::mutex print_lock;

std::optional<HoldState>& holdFor(const std::string& axis);
void resetState();  // fresh slate: holds cleared, bypass off, at line start

// Display + measurement helpers (port of _num / _disp_off / _dir_label / _target_rate).
std::string num(double x);
double dispOff(const std::string& axis, double off);
std::string dirLabel(const std::string& axis, double d);
double targetRate(const std::string& axis, double dist);

// Hold-session milestones (port of _begin_hold / _on_move / _end_hold).
void beginHold(const std::string& axis);
void onMove(const std::string& axis, double off);
void endHold(const std::string& axis);

// Raw output (port of _line / _gauge).
void line(const std::string& msg = "");
void gauge(const std::string& text);

// Per-event state machine for the tuning reader (port of the inline logic in _reader). Caller
// holds g.lock. Returns true if the event was consumed (not forwarded to the pass-through UI).
bool processEvent(const InputEvent& ev, const std::shared_ptr<IUInput>& ui);

// Per-device reader loop (port of _reader). Runs until stop is set or the device is lost.
void reader(const std::string& path, const std::shared_ptr<IInputDevice>& dev,
            const std::shared_ptr<IUInput>& ui, StopEvent* stop);

// Hot-reload (port of _maybe_reload / _reload_poller / _wait_for_matches).
void maybeReload();
void reloadPoller(StopEvent* stop);
std::optional<std::vector<std::string>> waitForMatches(StopEvent* stop);

}  // namespace veloscroll::tuning

#endif  // VELOSCROLL_TUNING_H
