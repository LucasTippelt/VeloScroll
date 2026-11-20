#include "bench/bench.h"

#include <cctype>
#include <chrono>
#include <thread>

namespace vsbench {

// Stream `step` REL events on `code` at 500 Hz until `deadline` or `counts` is exhausted; then
// sleep out the rest of the window with the button still held.
static void streamThenHold(BenchMouse& mouse, int code, int step, int counts, double duration) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(duration);
    int total = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        if (total < counts) {
            mouse.emitRel(code, step);
            total++;
            std::this_thread::sleep_for(std::chrono::microseconds(2000));  // 500 Hz
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));  // hold at full distance
        }
    }
}

// hold: press BTN_SIDE, stream REL_Y at 500 Hz (+1 count each) to full distance, then hold the
// button for the rest of the window. The daemon clamps the offset at +/-FULL, so the wheel rate
// saturates at MAX_RATE once full is reached.
void emitHold(BenchMouse& mouse, double duration, int fullCounts) {
    mouse.pressSide();
    streamThenHold(mouse, veloscroll::ecode::REL_Y, 1, fullCounts, duration);
    mouse.releaseSide();
}

// hold_h: the horizontal-axis twin of hold — press SCROLL_BTN_H (BTN_EXTRA) and stream REL_X to
// the full horizontal distance, exercising the h_offset / REL_HWHEEL emission path.
void emitHoldH(BenchMouse& mouse, double duration, int fullCounts) {
    mouse.pressSideH();
    streamThenHold(mouse, veloscroll::ecode::REL_X, 1, fullCounts, duration);
    mouse.releaseSideH();
}

// reverse: hold at full scale in the negative direction — the negative clamp and the negative
// wheel output path.
void emitReverse(BenchMouse& mouse, double duration, int fullCounts) {
    mouse.pressSide();
    streamThenHold(mouse, veloscroll::ecode::REL_Y, -1, fullCounts, duration);
    mouse.releaseSide();
}

// ramp: hold and sweep the offset 0 -> +FULL -> -FULL -> ... at 2000 counts/s (4 counts per
// 2 ms tick), so the rate curve is exercised across its whole range in both directions.
void emitRamp(BenchMouse& mouse, double duration, int fullCounts) {
    mouse.pressSide();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(duration);
    int off = 0;
    int dir = 1;  // +1 = ramping up toward +FULL, -1 = ramping down toward -FULL
    while (std::chrono::steady_clock::now() < deadline) {
        for (int i = 0; i < 4; i++) {
            if (off >= fullCounts) dir = -1;
            else if (off <= -fullCounts) dir = 1;
            off += dir;
            mouse.emitRel(veloscroll::ecode::REL_Y, dir);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(2000));  // 500 Hz ticks, 4 counts each
    }
    mouse.releaseSide();
}

// chatter: rapid press/release cycles — press, move past the deadzone, hold briefly, release,
// pause. Exercises the press->emit latency and the release/reset path repeatedly.
void emitChatter(BenchMouse& mouse, double duration) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(duration);
    while (std::chrono::steady_clock::now() < deadline) {
        mouse.pressSide();
        for (int i = 0; i < 100; i++) {  // 200 ms of movement: crosses the deadzone, starts emitting
            mouse.emitRel(veloscroll::ecode::REL_Y, 1);
            std::this_thread::sleep_for(std::chrono::microseconds(2000));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));  // hold at ~100 counts
        mouse.releaseSide();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));  // released gap
    }
}

// burst: n REL events as fast as possible while not held — pure pass-through (the cursor moves).
void emitBurst(BenchMouse& mouse, int n) {
    for (int i = 0; i < n; i++) {
        mouse.emitRel(veloscroll::ecode::REL_X, (i % 2 == 0) ? 1 : -1);
    }
}

// Parse one "latency: ..." line from the daemon's LATENCY_LOG stdout into the result fields.
// The line format (veloscroll latBuildLine):
//   latency: input p50=..ms p95=..ms max=..ms n=.. | tick period=..ms overrun_max=..ms overruns=..
//            | press->emit=..ms crossing->emit=..ms (n=..) | uinput_write_max=..ms
void parseLatencyLine(const std::string& line, WorkloadResult& r) {
    auto extract = [&](const std::string& key) -> std::optional<double> {
        size_t pos = line.find(key);
        if (pos == std::string::npos) return std::nullopt;
        pos += key.size();
        size_t numStart = pos;
        while (pos < line.size() &&
               (std::isdigit(static_cast<unsigned char>(line[pos])) || line[pos] == '.' || line[pos] == '-'))
            pos++;
        if (pos == numStart) return std::nullopt;
        return std::stod(line.substr(numStart, pos - numStart));
    };
    if (auto v = extract("press->emit=")) r.pressEmitMs = *v;
    if (auto v = extract("crossing->emit=")) r.crossingEmitMs = *v;
    if (auto v = extract("tick period=")) r.tickPeriodMs = *v;
    if (auto v = extract("uinput_write_max=")) r.uinputWriteMaxMs = *v;
}

}  // namespace vsbench
