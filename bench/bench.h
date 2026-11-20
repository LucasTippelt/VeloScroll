#ifndef VELOSCROLL_BENCH_H
#define VELOSCROLL_BENCH_H

// veloscroll-bench: a dev-only harness that drives the daemon under test as a subprocess under
// identical, deterministic uinput workloads and measures CPU%, peak RSS, emitted events, and
// latency (parsed from the daemon's own LATENCY_LOG lines). Never installed. Needs root or
// input-group + /dev/uinput access. See docs/BENCHMARK.md for the methodology.

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "config.h"

namespace vsbench {

// The scripted uinput virtual mouse ("bench-mouse") the daemon under test grabs.
class BenchMouse {
public:
    BenchMouse();
    ~BenchMouse();
    BenchMouse(const BenchMouse&) = delete;
    BenchMouse& operator=(const BenchMouse&) = delete;
    bool ok() const { return ok_; }
    const std::string& error() const { return error_; }
    void emitKey(int code, int value);  // EV_KEY + SYN
    void emitRel(int code, int value);  // EV_REL + SYN
    void pressSide();
    void releaseSide();
    void pressSideH();   // the horizontal scroll button (BTN_EXTRA, SCROLL_BTN_H)
    void releaseSideH();

private:
    std::shared_ptr<veloscroll::IUInput> ui_;
    bool ok_ = false;
    std::string error_;
};

// Discovers the daemon's own output device (name "veloscroll-mouse") and counts emitted events
// end-to-end in a reader thread.
class OutputCounter {
public:
    OutputCounter();
    ~OutputCounter();
    OutputCounter(const OutputCounter&) = delete;
    OutputCounter& operator=(const OutputCounter&) = delete;
    bool ok() const { return ok_; }
    const std::string& error() const { return error_; }
    void start();
    void stop();
    struct Counts {
        long wheel = 0;        // REL_WHEEL + REL_WHEEL_HI_RES
        long hwheel = 0;       // REL_HWHEEL + REL_HWHEEL_HI_RES
        long passThrough = 0;  // every event seen at the output device
    };
    Counts take();  // return and reset the accumulated counts

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool ok_ = false;
    std::string error_;
};

// One workload's measured result (median over iterations).
struct WorkloadResult {
    std::string name;
    double cpuPct = 0.0;
    double peakRssKb = 0.0;
    long emissions = 0;      // wheel + hwheel events emitted by the daemon
    long passThrough = 0;    // events seen at the output device (burst no-loss check)
    double startupMs = -1.0;  // startup workload only
    std::optional<double> pressEmitMs;
    std::optional<double> crossingEmitMs;
    std::optional<double> tickPeriodMs;
    std::optional<double> uinputWriteMaxMs;
};

// One daemon under test: the command to spawn plus a short label for the results file
// (defaults to the command itself).
struct DaemonSpec {
    std::string label;
    std::string cmd;  // e.g. "python3 /path/veloscroll.py" or "/path/veloscroll"
};

// One daemon's measured results (its full workload suite).
struct DaemonResult {
    std::string label;
    std::string cmd;
    std::vector<WorkloadResult> workloads;
};

struct BenchConfig {
    std::vector<DaemonSpec> daemons;  // benchmarked one after another, combined into one results file
    std::string outPath;              // --out results.json (empty = table only)
    double duration = 10.0;           // seconds per workload window
    int iterations = 3;
};

// Workload event patterns + latency-line parsing (workload.cpp).
void emitHold(BenchMouse& mouse, double duration, int fullCounts);
void emitHoldH(BenchMouse& mouse, double duration, int fullCounts);
void emitReverse(BenchMouse& mouse, double duration, int fullCounts);
void emitRamp(BenchMouse& mouse, double duration, int fullCounts);
void emitChatter(BenchMouse& mouse, double duration);
void emitBurst(BenchMouse& mouse, int n);
void parseLatencyLine(const std::string& line, WorkloadResult& r);

// Run the full benchmark over every daemon in cfg. Returns 0 on success, 1 on failure,
// 2 on skip (/dev/uinput unavailable).
int runBenchmark(const BenchConfig& cfg);

}  // namespace vsbench

#endif  // VELOSCROLL_BENCH_H
