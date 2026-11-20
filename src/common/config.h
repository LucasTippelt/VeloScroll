#ifndef VELOSCROLL_CONFIG_H
#define VELOSCROLL_CONFIG_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "evdev.h"
#include "ini_parser.h"
#include "logging.h"
#include "value.h"

namespace veloscroll {

// A settable/waitable stop flag (mirrors Python threading.Event).
class StopEvent {
public:
    void set() {
        std::lock_guard<std::mutex> g(m_);
        set_ = true;
        cv_.notify_all();
    }
    bool isSet() const {
        std::lock_guard<std::mutex> g(m_);
        return set_;
    }
    void reset() {
        std::lock_guard<std::mutex> g(m_);
        set_ = false;
    }
    // Wait up to `seconds`; returns true if set, false on timeout.
    bool wait(double seconds) {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait_for(lk, std::chrono::duration<double>(seconds), [this] { return set_; });
        return set_;
    }
private:
    mutable std::mutex m_;
    std::condition_variable cv_;
    bool set_ = false;
};

// A daemon-managed thread that reports liveness (mirrors Python Thread.is_alive()).
struct ManagedThread {
    std::thread thread;
    std::atomic<bool> alive{true};
    explicit ManagedThread(std::function<void()> f)
        : thread([this, f = std::move(f)]() {
              f();
              alive.store(false);
          }) {}
    ~ManagedThread() {
        if (thread.joinable()) thread.join();  // a reaped/dead thread is joined here; never destroyed joinable
    }
    bool isAlive() const { return alive.load(); }
    void join() {
        if (thread.joinable()) thread.join();
    }
};

// The latency debug state (LATENCY_LOG): per-second windows + per-hold timestamps.
struct LatState {
    std::vector<double> input;
    std::vector<double> periods;
    double overrun_max = 0.0;
    int overruns = 0;
    std::vector<double> press_emit;
    std::vector<double> crossing_emit;
    double uinput_max = 0.0;
    std::optional<double> press_ts;
    std::optional<double> cross_ts;
    bool first_emitted = false;
    std::optional<double> ts_offset;
    bool input_ok = true;
};

// The global daemon state (mirrors veloscroll.py module-level globals).
struct Daemon {
    // The 30 effective config values (defaults overlaid with config.ini).
    std::map<std::string, Value> values;

    // Derived counts (inches * DPI).
    double DEADZONE = 0, FULL = 0, DEADZONE_H = 0, FULL_H = 0;

    // Held-session state.
    bool held = false, held_v = false, held_h = false;
    std::string mode = "v";
    double offset = 0, h_offset = 0;
    int64_t acc_notch = 0;
    bool ticker_reset = true;
    bool btn_left_down = false;
    bool scroll_bypass = false;

    // Supervisor-managed readers + bookkeeping.
    std::map<std::string, std::shared_ptr<ManagedThread>> active;
    std::map<std::string, std::shared_ptr<IInputDevice>> devices;
    std::map<std::string, double> last_fail_log;
    std::map<std::string, std::shared_ptr<StopEvent>> read_stop;
    std::map<std::string, double> release_ts;

    // Config hot-reload state.
    std::optional<std::pair<int64_t, int64_t>> cfg_stat;      // (mtime_ns, size)
    std::optional<std::pair<std::string, int>> cfg_load_info; // (path, override count)

    // State/distance feed gating.
    bool state_writing = false;
    bool state_reload_ok = true;
    std::optional<std::string> state_reload_error;
    double smooth_rate = 0.0;
    bool dist_held_published = false;
    double state_write_warn_ts = 0.0;
    double distance_write_warn_ts = 0.0;
    double cleanup_feed_warn_ts = 0.0;

    // Latency debug state.
    LatState lat;

    // Paths (env-overridable).
    std::string CONFIG_PATH, STATE_PATH, DISTANCE_PATH;

    // Helper-script constants (not config keys; settable by tests, e.g. DE_WM monkeypatch).
    std::string DE_WM = "kde-plasma";
    std::string VIRTUAL_NAME = "veloscroll-mouse";
    std::string DAEMON_VERSION = "2.1.0";

    // The virtual mouse + advertised USB id.
    std::shared_ptr<IUInput> ui;
    std::optional<std::tuple<int, int, int>> ui_id;

    // Injectable device factories (production = real; tests = fakes).
    DeviceFactory device_factory;
    UInputFactory uinput_factory;
    using ListDevicesFactory = std::function<std::vector<std::string>()>;
    ListDevicesFactory list_devices_factory;

    // Cooperative stop for the infinite-loop threads (ticker/supervisor).
    StopEvent stop;
    double supervisor_interval = 2.0;  // seconds; tests shrink it for fast iterations

    std::mutex lock;
};

extern Daemon g;

// Convenience accessors over the global g.values (used by the daemon loops and config layer).
bool getBool(const std::string& key);
double getDouble(const std::string& key);
int64_t getInt(const std::string& key);
// Effective value with None -> fallback key (the *_H fall-back rule).
double effDouble(const std::string& key, const std::string& fallback);

// Reset the global daemon to the fresh-import state (pure defaults, no config loaded, no
// runtime state, default factories). The C++ equivalent of re-importing the module — used by
// the test harness to give every test a clean slate.
void resetDaemon();

// --- config layer ---
const std::map<std::string, Value>& defaults();
const std::vector<std::string>& daemonKeys();
const std::vector<std::string>& guiKeys();

Value parseIniValue(const std::string& key, const std::string& raw); // throws ConfigError
std::map<std::string, Value> loadConfig();                           // throws ConfigError
std::vector<std::string> checkConfig(const std::map<std::string, Value>& v);
std::vector<std::tuple<std::string, Value, Value>> applyValues(const std::map<std::string, Value>& v);
void maybeReloadConfig();
bool deviceSelected(const std::shared_ptr<IInputDevice>& d);
std::set<std::string> findMatches();

// Startup block (load/check/apply + "config loaded" line); exits(1) on config error.
void startup();

// --- state/distance feeds ---
void cleanupFeed(const std::string& path);
void writeStateNolock();
void writeState();
void writeDistanceNolock();
void writeDistance();

// --- latency debug ---
std::string latencyModel();
double pct(const std::vector<double>& sortedVals, int p);
std::optional<std::string> latBuildLine();
void latInputSample(const InputEvent& ev, double nowMono);
void latResetHold();
void latResetWindows();

// --- monotonic clock helper (seconds) ---
double monoNow();

} // namespace veloscroll

#endif // VELOSCROLL_CONFIG_H
