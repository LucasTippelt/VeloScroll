#include "bench/bench.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

namespace vsbench {

namespace {

bool uinputAvailable() {
    int fd = ::open("/dev/uinput", O_WRONLY);
    if (fd < 0) return false;
    ::close(fd);
    return true;
}

std::string makeTempDir() {
    std::string path = "/tmp/veloscroll-bench-" + std::to_string(::getpid());
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return path;
}

void writeConfig(const std::string& path) {
    std::ofstream f(path);
    f << "[veloscroll]\n"
      << "NAME_MATCH = bench-mouse\n"
      << "SCROLL_BTN_H = BTN_EXTRA\n"  // enable the horizontal axis for the hold_h workload
      << "LATENCY_LOG = true\n"
      << "LOG_LEVEL = 2\n";
}

// utime+stime (jiffies) summed over every thread of the process.
double readCpuTicks(pid_t pid) {
    double total = 0.0;
    std::string taskDir = "/proc/" + std::to_string(pid) + "/task";
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(taskDir, ec)) {
        if (!entry.is_directory()) continue;
        std::ifstream f(entry.path().string() + "/stat");
        std::string content;
        std::getline(f, content);
        size_t lastParen = content.rfind(')');  // comm can contain spaces/parens
        if (lastParen == std::string::npos || lastParen + 2 >= content.size()) continue;
        std::istringstream iss(content.substr(lastParen + 2));
        std::vector<std::string> tok;
        std::string t;
        while (iss >> t) tok.push_back(t);
        // after ')': tokens[0]=state(field 3) ... utime=field 14=tokens[11], stime=field 15=tokens[12]
        if (tok.size() >= 13) total += std::stod(tok[11]) + std::stod(tok[12]);
    }
    return total;
}

double readPeakRssKb(pid_t pid) {
    std::ifstream f("/proc/" + std::to_string(pid) + "/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmHWM:", 0) == 0) {
            std::istringstream iss(line.substr(6));
            double kb;
            iss >> kb;
            return kb;
        }
    }
    return 0.0;
}

double monoNow() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <typename T>
T median(std::vector<T> v) {
    if (v.empty()) return T{};
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    if (n % 2 == 1) return v[n / 2];
    return (v[n / 2 - 1] + v[n / 2]) / 2;
}

// The daemon under test, run as a subprocess with its stdout captured (for the "grabbed" line
// and the LATENCY_LOG lines).
class DaemonProc {
public:
    DaemonProc(std::string cmd, std::string configPath, std::string statePath, std::string distancePath)
        : cmd_(std::move(cmd)), configPath_(std::move(configPath)), statePath_(std::move(statePath)),
          distancePath_(std::move(distancePath)) {}
    ~DaemonProc() { kill(); }
    bool spawn() {
        int pipefd[2];
        if (::pipe(pipefd) < 0) return false;
        pid_ = ::fork();
        if (pid_ < 0) {
            ::close(pipefd[0]);
            ::close(pipefd[1]);
            return false;
        }
        if (pid_ == 0) {
            ::close(pipefd[0]);
            if (::dup2(pipefd[1], STDOUT_FILENO) < 0) _exit(127);
            ::close(pipefd[1]);
            ::setenv("VELOSCROLL_CONFIG", configPath_.c_str(), 1);
            ::setenv("VELOSCROLL_STATE_FILE", statePath_.c_str(), 1);
            ::setenv("VELOSCROLL_DISTANCE_FILE", distancePath_.c_str(), 1);
            std::vector<std::string> argv;
            std::istringstream iss(cmd_);
            std::string tok;
            while (iss >> tok) argv.push_back(tok);
            if (argv.empty()) _exit(127);
            std::vector<char*> cargv;
            for (auto& a : argv) cargv.push_back(&a[0]);
            cargv.push_back(nullptr);
            ::execvp(cargv[0], cargv.data());
            _exit(127);
        }
        ::close(pipefd[1]);
        outFd_ = pipefd[0];
        reader_ = std::thread([this] {
            char buf[4096];
            while (true) {
                ssize_t n = ::read(outFd_, buf, sizeof(buf));
                if (n <= 0) break;
                for (ssize_t i = 0; i < n; i++) {
                    if (buf[i] == '\n') {
                        std::string line = lineBuf_;
                        lineBuf_.clear();
                        if (line.find("grabbed") != std::string::npos) grabbed_.store(true);
                        if (line.rfind("latency:", 0) == 0) {
                            std::lock_guard<std::mutex> lk(mu_);
                            latencyLines_.push_back(line);
                        }
                    } else {
                        lineBuf_ += buf[i];
                    }
                }
            }
        });
        return true;
    }
    pid_t pid() const { return pid_; }
    double waitForGrabbed(double timeout = 30.0) {
        auto start = std::chrono::steady_clock::now();
        auto deadline = start + std::chrono::duration<double>(timeout);
        while (std::chrono::steady_clock::now() < deadline) {
            if (grabbed_.load())
                return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (::kill(pid_, 0) != 0) return -1.0;  // daemon exited (e.g. config error)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return -1.0;
    }
    std::vector<std::string> drainLatency() {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<std::string> out = std::move(latencyLines_);
        latencyLines_.clear();
        return out;
    }
    void kill() {
        if (pid_ > 0) {
            ::kill(pid_, SIGTERM);
            for (int i = 0; i < 50; i++) {
                int status;
                if (::waitpid(pid_, &status, WNOHANG) == pid_) { pid_ = -1; break; }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            if (pid_ > 0) {
                ::kill(pid_, SIGKILL);
                int status;
                ::waitpid(pid_, &status, 0);
                pid_ = -1;
            }
        }
        if (reader_.joinable()) reader_.join();
    }

private:
    std::string cmd_, configPath_, statePath_, distancePath_;
    pid_t pid_ = -1;
    int outFd_ = -1;
    std::thread reader_;
    std::mutex mu_;
    std::vector<std::string> latencyLines_;
    std::string lineBuf_;
    std::atomic<bool> grabbed_{false};
};

// Run one workload window: reset the counter, sample CPU at the start, drive the events, sample
// CPU at the end, take the emission counts, and parse the latency lines emitted during the window.
WorkloadResult runWorkload(const std::string& name, BenchMouse& mouse, OutputCounter& counter,
                           DaemonProc& daemon, const BenchConfig& cfg) {
    WorkloadResult r;
    r.name = name;
    counter.take();  // reset the accumulated counts
    counter.start();
    double t0 = monoNow();
    double cpu0 = readCpuTicks(daemon.pid());
    const int fullCounts = 4000;  // FULL_IN * DPI at the defaults (2.5 * 1600)
    if (name == "idle") {
        std::this_thread::sleep_for(std::chrono::duration<double>(cfg.duration));
    } else if (name == "hold") {
        emitHold(mouse, cfg.duration, fullCounts);
    } else if (name == "hold_h") {
        emitHoldH(mouse, cfg.duration, fullCounts);
    } else if (name == "reverse") {
        emitReverse(mouse, cfg.duration, fullCounts);
    } else if (name == "ramp") {
        emitRamp(mouse, cfg.duration, fullCounts);
    } else if (name == "chatter") {
        emitChatter(mouse, cfg.duration);
    } else if (name == "burst") {
        emitBurst(mouse, 1000);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));  // let the burst flush
    } else if (name == "burst_big") {
        emitBurst(mouse, 20000);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));  // let the burst flush
    } else if (name == "sustained") {
        emitHold(mouse, 3.0 * cfg.duration, fullCounts);  // long steady-state window
    }
    double t1 = monoNow();
    double cpu1 = readCpuTicks(daemon.pid());
    counter.stop();
    auto counts = counter.take();
    r.emissions = counts.wheel + counts.hwheel;
    r.passThrough = counts.passThrough;
    double deltaSec = std::max(1e-6, t1 - t0);
    r.cpuPct = ((cpu1 - cpu0) / (double)sysconf(_SC_CLK_TCK)) / deltaSec * 100.0;
    r.peakRssKb = readPeakRssKb(daemon.pid());
    for (const auto& line : daemon.drainLatency()) {
        WorkloadResult tmp;
        parseLatencyLine(line, tmp);
        if (tmp.pressEmitMs) r.pressEmitMs = r.pressEmitMs ? std::max(*r.pressEmitMs, *tmp.pressEmitMs) : *tmp.pressEmitMs;
        if (tmp.crossingEmitMs) r.crossingEmitMs = r.crossingEmitMs ? std::max(*r.crossingEmitMs, *tmp.crossingEmitMs) : *tmp.crossingEmitMs;
        if (tmp.tickPeriodMs) r.tickPeriodMs = r.tickPeriodMs ? std::max(*r.tickPeriodMs, *tmp.tickPeriodMs) : *tmp.tickPeriodMs;
        if (tmp.uinputWriteMaxMs) r.uinputWriteMaxMs = r.uinputWriteMaxMs ? std::max(*r.uinputWriteMaxMs, *tmp.uinputWriteMaxMs) : *tmp.uinputWriteMaxMs;
    }
    return r;
}

std::string fmtOpt(const std::optional<double>& v) { return v ? std::to_string(*v) : std::string("null"); }

void printTable(const std::string& daemonCmd, const std::vector<WorkloadResult>& results) {
    std::cout << "veloscroll-bench: " << daemonCmd << "\n";
    std::cout << "workload   cpu%   rss_kb  emissions  passthrough  startup_ms  press->emit  crossing->emit  tick  uinput_max\n";
    for (const auto& r : results) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%-10s %5.1f %7.0f %9ld %11ld %11.1f %12s %15s %5s %10s",
                      r.name.c_str(), r.cpuPct, r.peakRssKb, r.emissions, r.passThrough, r.startupMs,
                      fmtOpt(r.pressEmitMs).c_str(), fmtOpt(r.crossingEmitMs).c_str(),
                      fmtOpt(r.tickPeriodMs).c_str(), fmtOpt(r.uinputWriteMaxMs).c_str());
        std::cout << buf << "\n";
    }
}

void writeJson(const std::string& path, const std::vector<DaemonResult>& all) {
    std::ofstream f(path);
    f << "{\n  \"daemons\": [\n";
    for (size_t d = 0; d < all.size(); d++) {
        const auto& dr = all[d];
        f << "    {\n      \"daemon\": \"" << dr.label << "\",\n      \"command\": \"" << dr.cmd
          << "\",\n      \"workloads\": [\n";
        const auto& results = dr.workloads;
        for (size_t i = 0; i < results.size(); i++) {
            const auto& r = results[i];
            f << "        {\"name\": \"" << r.name << "\", \"cpu_pct\": " << r.cpuPct
              << ", \"peak_rss_kb\": " << r.peakRssKb << ", \"emissions\": " << r.emissions
              << ", \"passthrough\": " << r.passThrough << ", \"startup_ms\": "
              << (r.startupMs < 0 ? "null" : std::to_string(r.startupMs))
              << ", \"press_emit_ms\": " << fmtOpt(r.pressEmitMs)
              << ", \"crossing_emit_ms\": " << fmtOpt(r.crossingEmitMs)
              << ", \"tick_period_ms\": " << fmtOpt(r.tickPeriodMs)
              << ", \"uinput_write_max_ms\": " << fmtOpt(r.uinputWriteMaxMs) << "}";
            if (i + 1 < results.size()) f << ",";
            f << "\n";
        }
        f << "      ]\n    }";
        if (d + 1 < all.size()) f << ",";
        f << "\n";
    }
    f << "  ]\n}\n";
}

}  // namespace

int runBenchmark(const BenchConfig& cfg) {
    if (!uinputAvailable()) {
        std::cerr << "veloscroll-bench: /dev/uinput not available — skipping\n";
        return 2;
    }
    std::string tmpdir = makeTempDir();
    std::string configPath = tmpdir + "/config.ini";
    std::string statePath = tmpdir + "/state";
    std::string distancePath = tmpdir + "/distance";
    writeConfig(configPath);

    BenchMouse mouse;
    if (!mouse.ok()) {
        // No /dev/uinput access (or no permission to create a device) — skip, don't fail.
        std::cerr << "veloscroll-bench: could not create bench-mouse (" << mouse.error()
                  << ") — skipping\n";
        return 2;
    }
    const std::vector<std::string> workloads = {
        "idle", "hold", "hold_h", "reverse", "ramp", "chatter", "burst", "burst_big", "sustained"};

    std::vector<DaemonResult> all;
    for (const auto& spec : cfg.daemons) {
        // The counter binds to this daemon's output device, so it is (re)created per daemon,
        // after the daemon has grabbed the bench-mouse.
        DaemonProc daemon(spec.cmd, configPath, statePath, distancePath);
        if (!daemon.spawn()) {
            std::cerr << "veloscroll-bench: could not spawn daemon: " << spec.cmd << "\n";
            return 1;
        }
        double startupMs = daemon.waitForGrabbed(30.0);
        if (startupMs < 0) {
            std::cerr << "veloscroll-bench: daemon did not grab the bench-mouse (config error?)\n";
            daemon.kill();
            return 1;
        }
        OutputCounter counter;
        if (!counter.ok()) {
            std::cerr << "veloscroll-bench: " << counter.error() << "\n";
            daemon.kill();
            return 1;
        }

        std::vector<WorkloadResult> results;
        for (const auto& name : workloads) {
            std::vector<double> cpu, rss;
            std::vector<long> emit, pass;
            std::vector<double> pe, ce, tp, um;
            for (int it = 0; it < cfg.iterations; it++) {
                WorkloadResult r = runWorkload(name, mouse, counter, daemon, cfg);
                cpu.push_back(r.cpuPct);
                rss.push_back(r.peakRssKb);
                emit.push_back(r.emissions);
                pass.push_back(r.passThrough);
                if (r.pressEmitMs) pe.push_back(*r.pressEmitMs);
                if (r.crossingEmitMs) ce.push_back(*r.crossingEmitMs);
                if (r.tickPeriodMs) tp.push_back(*r.tickPeriodMs);
                if (r.uinputWriteMaxMs) um.push_back(*r.uinputWriteMaxMs);
            }
            WorkloadResult m;
            m.name = name;
            m.cpuPct = median(cpu);
            m.peakRssKb = median(rss);
            m.emissions = median(emit);
            m.passThrough = median(pass);
            if (!pe.empty()) m.pressEmitMs = median(pe);
            if (!ce.empty()) m.crossingEmitMs = median(ce);
            if (!tp.empty()) m.tickPeriodMs = median(tp);
            if (!um.empty()) m.uinputWriteMaxMs = median(um);
            results.push_back(m);
        }
        WorkloadResult startup;
        startup.name = "startup";
        startup.startupMs = startupMs;
        results.push_back(startup);

        DaemonResult dr;
        dr.label = spec.label;
        dr.cmd = spec.cmd;
        dr.workloads = std::move(results);
        printTable(spec.cmd, dr.workloads);
        all.push_back(std::move(dr));

        daemon.kill();
    }

    if (!cfg.outPath.empty()) writeJson(cfg.outPath, all);

    std::error_code ec;
    std::filesystem::remove_all(tmpdir, ec);
    return 0;
}

}  // namespace vsbench
