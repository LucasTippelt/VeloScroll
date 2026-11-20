#include "config.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>

#include "logging.h"

namespace fs = std::filesystem;

namespace veloscroll {

Daemon g;

double monoNow() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static double wallNow() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
// Portable st_mtime_ns (the GNU field is not available without _GNU_SOURCE).
static int64_t mtimeNs(const struct stat& st) {
    return (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
}

// --- registry + defaults ---

static const std::vector<std::string> kDaemonKeys = {
    "NAME_MATCH", "DEVICE_MATCH", "SCROLL_BTN", "DISABLED_BTN", "SCROLL_BTN_H",
    "TOGGLE_SCROLL", "TOGGLE_SCROLL_H", "VERTICAL_H", "LEFT_CLICK_RESET",
    "DPI", "DEADZONE_IN", "FULL_IN", "MAX_RATE", "MIN_RATE",
    "CURVE", "DEADZONE_IN_H", "FULL_IN_H", "MIN_RATE_H", "MAX_RATE_H", "CURVE_H",
    "OUT_SMOOTH_H", "OUT_SMOOTH", "INVERT", "INVERT_H", "TICK", "LOG_LEVEL", "LATENCY_LOG",
    "MAX_BACKUPS", "STATE_FILE", "DISTANCE_FILE"};

static const std::vector<std::string> kGuiKeys = {"STARTUP_TAB", "CURSOR_READOUT", "GHOST_CURSOR", "TRAY_LED"};

const std::vector<std::string>& daemonKeys() { return kDaemonKeys; }
const std::vector<std::string>& guiKeys() { return kGuiKeys; }

const std::map<std::string, Value>& defaults() {
    static const std::map<std::string, Value> d = {
        {"NAME_MATCH", v_str("Fallback")},
        {"DEVICE_MATCH", v_none()},
        {"SCROLL_BTN", v_int(ecode::BTN_SIDE)},
        {"DISABLED_BTN", v_none()},
        {"SCROLL_BTN_H", v_none()},
        {"TOGGLE_SCROLL", v_bool(false)},
        {"TOGGLE_SCROLL_H", v_none()},
        {"VERTICAL_H", v_bool(false)},
        {"LEFT_CLICK_RESET", v_bool(true)},
        {"DPI", v_double(1600.0)},
        {"DEADZONE_IN", v_double(0.02)},
        {"FULL_IN", v_double(2.5)},
        {"MAX_RATE", v_double(130.0)},
        {"MIN_RATE", v_double(4.0)},
        {"CURVE", v_double(0.5)},
        {"DEADZONE_IN_H", v_none()},
        {"FULL_IN_H", v_none()},
        {"MIN_RATE_H", v_none()},
        {"MAX_RATE_H", v_none()},
        {"CURVE_H", v_none()},
        {"OUT_SMOOTH_H", v_none()},
        {"OUT_SMOOTH", v_double(0.8)},
        {"INVERT", v_bool(false)},
        {"INVERT_H", v_none()},
        {"TICK", v_double(0.004)},
        {"LOG_LEVEL", v_int(2)},
        {"LATENCY_LOG", v_bool(false)},
        {"MAX_BACKUPS", v_int(5)},
        {"STATE_FILE", v_bool(false)},
        {"DISTANCE_FILE", v_bool(false)},
    };
    return d;
}

// Initialize the global Daemon to the fresh-import state (pure defaults, no config file,
// no side effects: no file I/O, no stdout). The actual startup (load/apply/log) is explicit.
static void initGlobal() {
    g.values = defaults();
    g.DEADZONE = as_double(g.values["DEADZONE_IN"]) * as_double(g.values["DPI"]);
    g.FULL = as_double(g.values["FULL_IN"]) * as_double(g.values["DPI"]);
    g.DEADZONE_H = (is_none(g.values["DEADZONE_IN_H"]) ? as_double(g.values["DEADZONE_IN"])
                                                       : as_double(g.values["DEADZONE_IN_H"])) *
                   as_double(g.values["DPI"]);
    g.FULL_H = (is_none(g.values["FULL_IN_H"]) ? as_double(g.values["FULL_IN"])
                                               : as_double(g.values["FULL_IN_H"])) *
               as_double(g.values["DPI"]);
    const char* cfg = std::getenv("VELOSCROLL_CONFIG");
    g.CONFIG_PATH = cfg ? cfg : "/etc/veloscroll/config.ini";
    const char* sf = std::getenv("VELOSCROLL_STATE_FILE");
    g.STATE_PATH = sf ? sf : "/run/veloscroll/state";
    const char* df = std::getenv("VELOSCROLL_DISTANCE_FILE");
    g.DISTANCE_PATH = df ? df : "/run/veloscroll/distance";
    g.device_factory = [](const std::string& p) { return openRealDevice(p); };
    g.uinput_factory = [](const CapSet& c, const std::string& n, int v, int p, int ver) {
        return createRealUInput(c, n, v, p, ver);
    };
    g.list_devices_factory = []() { return listDevices(); };
    g.DE_WM = "kde-plasma";
    g.VIRTUAL_NAME = "veloscroll-mouse";
    g.DAEMON_VERSION = "2.1.0";
}
static const bool kInitialized = (initGlobal(), true);

// --- convenience accessors over g.values ---
static Value& val(const std::string& k) { return g.values[k]; }
bool getBool(const std::string& k) { return is_bool(val(k)) && as_bool(val(k)); }
double getDouble(const std::string& k) {
    if (is_float(val(k))) return as_double(val(k));
    if (is_int(val(k))) return (double)as_int(val(k));
    return 0.0;
}
int64_t getInt(const std::string& k) {
    if (is_int(val(k))) return as_int(val(k));
    if (is_bool(val(k))) return (int64_t)as_bool(val(k));
    return 0;
}
// Effective value with None -> fallback key (the *_H fall-back rule).
double effDouble(const std::string& k, const std::string& fb) {
    return is_none(val(k)) ? getDouble(fb) : getDouble(k);
}
static std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Reset the global daemon to the fresh-import state (the C++ equivalent of re-importing the
// module): pure defaults, no config loaded, no runtime state, default factories.
void resetDaemon() {
    std::lock_guard<std::mutex> lk(g.lock);
    g.values = defaults();
    g.DEADZONE = getDouble("DEADZONE_IN") * getDouble("DPI");
    g.FULL = getDouble("FULL_IN") * getDouble("DPI");
    g.DEADZONE_H = effDouble("DEADZONE_IN_H", "DEADZONE_IN") * getDouble("DPI");
    g.FULL_H = effDouble("FULL_IN_H", "FULL_IN") * getDouble("DPI");
    g.held = g.held_v = g.held_h = false;
    g.mode = "v";
    g.offset = g.h_offset = 0;
    g.acc_notch = 0;
    g.ticker_reset = true;
    g.btn_left_down = false;
    g.scroll_bypass = false;
    g.active.clear();
    g.devices.clear();
    g.last_fail_log.clear();
    g.read_stop.clear();
    g.release_ts.clear();
    g.cfg_stat.reset();
    g.cfg_load_info.reset();
    g.state_writing = false;
    g.state_reload_ok = true;
    g.state_reload_error.reset();
    g.smooth_rate = 0.0;
    g.dist_held_published = false;
    g.state_write_warn_ts = 0.0;
    g.distance_write_warn_ts = 0.0;
    g.cleanup_feed_warn_ts = 0.0;
    g.lat = LatState();
    g.ui.reset();
    g.ui_id.reset();
    g.stop.reset();
    g.supervisor_interval = 2.0;
    const char* cfg = std::getenv("VELOSCROLL_CONFIG");
    g.CONFIG_PATH = cfg ? cfg : "/etc/veloscroll/config.ini";
    const char* sf = std::getenv("VELOSCROLL_STATE_FILE");
    g.STATE_PATH = sf ? sf : "/run/veloscroll/state";
    const char* df = std::getenv("VELOSCROLL_DISTANCE_FILE");
    g.DISTANCE_PATH = df ? df : "/run/veloscroll/distance";
    g.DE_WM = "kde-plasma";
    g.VIRTUAL_NAME = "veloscroll-mouse";
    g.DAEMON_VERSION = "2.1.0";
    g.device_factory = [](const std::string& p) { return openRealDevice(p); };
    g.uinput_factory = [](const CapSet& c, const std::string& n, int v, int p, int ver) {
        return createRealUInput(c, n, v, p, ver);
    };
    g.list_devices_factory = []() { return listDevices(); };
    set_log_level(2);
}

// --- _parse_ini_value ---

Value parseIniValue(const std::string& key, const std::string& raw) {
    if (key == "NAME_MATCH") return v_str(raw);
    if (key == "DEVICE_MATCH") {
        if (lower(raw) == "none") return v_none();
        std::string s = raw;
        for (auto& c : s) if (c == ',') c = ' ';
        std::vector<std::string> toks;
        {
            std::string cur;
            for (char c : s) {
                if (c == ' ' || c == '\t') {
                    if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
                } else cur += c;
            }
            if (!cur.empty()) toks.push_back(cur);
        }
        std::vector<int64_t> pair;
        for (const auto& t : toks) {
            try {
                size_t pos;
                int64_t v = std::stoll(t, &pos, 0);  // hex (0x46d) or decimal (1133)
                if (pos != t.size()) break;          // trailing junk -> stop
                pair.push_back(v);
            } catch (...) { break; }
        }
        if (pair.size() == 2 && toks.size() == 2) return v_pair(pair[0], pair[1]);
        if (raw.find('/') != std::string::npos && raw.find(',') == std::string::npos) return v_str(raw);
        throw ConfigError(key + " in " + g.CONFIG_PATH + ": expected vendor product pair or path");
    }
    if (key == "SCROLL_BTN" || key == "DISABLED_BTN" || key == "SCROLL_BTN_H") {
        if (lower(raw) == "none") {
            if (key == "SCROLL_BTN")
                throw ConfigError(key + " in " + g.CONFIG_PATH + ": 'none' is not allowed");
            return v_none();
        }
        int sym = btnCodeByName(raw);
        if (sym >= 0) return v_int(sym);
        try {
            size_t pos;
            int64_t v = std::stoll(raw, &pos, 10);
            if (pos != raw.size()) throw std::exception();
            return v_int(v);
        } catch (...) {
            throw ConfigError(key + " in " + g.CONFIG_PATH +
                              ": expected an evdev button name (e.g. BTN_SIDE) or a decimal code (got " +
                              repr(v_str(raw)) + ")");
        }
    }
    if (key == "INVERT" || key == "LATENCY_LOG" || key == "TOGGLE_SCROLL" || key == "VERTICAL_H" ||
        key == "LEFT_CLICK_RESET" || key == "STATE_FILE" || key == "DISTANCE_FILE") {
        std::string low = lower(raw);
        if (low == "true" || low == "yes" || low == "on" || low == "1") return v_bool(true);
        if (low == "false" || low == "no" || low == "off" || low == "0") return v_bool(false);
        throw ConfigError(key + " in " + g.CONFIG_PATH +
                          ": expected a boolean true/false/yes/no/on/off (got " + repr(v_str(raw)) + ")");
    }
    if (key == "INVERT_H" || key == "TOGGLE_SCROLL_H") {
        if (lower(raw) == "none") return v_none();
        std::string low = lower(raw);
        if (low == "true" || low == "yes" || low == "on" || low == "1") return v_bool(true);
        if (low == "false" || low == "no" || low == "off" || low == "0") return v_bool(false);
        throw ConfigError(key + " in " + g.CONFIG_PATH +
                          ": expected a boolean true/false/yes/no/on/off or none (got " + repr(v_str(raw)) + ")");
    }
    if (key == "LOG_LEVEL") {
        try {
            size_t pos;
            int64_t v = std::stoll(raw, &pos, 10);
            if (pos != raw.size()) throw std::exception();
            if (v < 0 || v > 3)
                throw ConfigError(key + " in " + g.CONFIG_PATH + ": must be in the range 0..3 (got " +
                                  std::to_string(v) + ")");
            return v_int(v);
        } catch (const ConfigError&) { throw; }
        catch (...) {
            throw ConfigError(key + " in " + g.CONFIG_PATH +
                              ": expected an integer 0..3 (got " + repr(v_str(raw)) + ")");
        }
    }
    if (key == "DEADZONE_IN_H" || key == "FULL_IN_H" || key == "MIN_RATE_H" || key == "MAX_RATE_H" ||
        key == "CURVE_H" || key == "OUT_SMOOTH_H") {
        if (lower(raw) == "none") return v_none();
        try {
            size_t pos;
            double v = std::stod(raw, &pos);
            if (pos != raw.size()) throw std::exception();
            return v_double(v);
        } catch (const ConfigError&) { throw; }
        catch (...) {
            throw ConfigError(key + " in " + g.CONFIG_PATH +
                              ": expected a number or none (got " + repr(v_str(raw)) + ")");
        }
    }
    if (key == "MAX_BACKUPS") {
        try {
            size_t pos;
            int64_t v = std::stoll(raw, &pos, 10);
            if (pos != raw.size()) throw std::exception();
            if (v < -1)
                throw ConfigError(key + " in " + g.CONFIG_PATH +
                                  ": must be >= -1 — use -1 (unlimited), 0 (backups disabled) or a positive number of backups to keep (got " +
                                  std::to_string(v) + ")");
            return v_int(v);
        } catch (const ConfigError&) { throw; }
        catch (...) {
            throw ConfigError(key + " in " + g.CONFIG_PATH +
                              ": expected an integer — use -1 (unlimited), 0 (backups disabled) or a positive number of backups to keep (got " +
                              repr(v_str(raw)) + ")");
        }
    }
    // plain floats: DPI, DEADZONE_IN, FULL_IN, MAX_RATE, MIN_RATE, CURVE, OUT_SMOOTH, TICK
    try {
        size_t pos;
        double v = std::stod(raw, &pos);
        if (pos != raw.size()) throw std::exception();
        return v_double(v);
    } catch (const ConfigError&) { throw; }
    catch (...) {
        throw ConfigError(key + " in " + g.CONFIG_PATH + ": expected a number (got " + repr(v_str(raw)) + ")");
    }
}

// --- load_config ---

std::map<std::string, Value> loadConfig() {
    std::map<std::string, Value> values = defaults();
    g.cfg_load_info.reset();
    std::ifstream f(g.CONFIG_PATH, std::ios::binary);
    if (!f) {
        std::error_code ec;
        if (!fs::exists(g.CONFIG_PATH, ec)) return values;  // FileNotFoundError -> pure defaults
        throw ConfigError("cannot read " + g.CONFIG_PATH + ": permission denied");
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();

    IniFile cp;
    try {
        cp = IniParser::parse(text);
    } catch (const ConfigError& exc) {
        throw ConfigError("malformed INI in " + g.CONFIG_PATH + ": " + exc.what());
    }
    for (const auto& sec : cp.sections)
        if (sec.name != "veloscroll")
            log(2, "config warning: unknown section [" + sec.name + "] in " + g.CONFIG_PATH + " — ignored");
    std::vector<std::string> errors;
    int n = 0;
    if (cp.hasSection("veloscroll")) {
        for (const auto& kv : cp.items("veloscroll")) {
            const std::string& key = kv.first;
            std::string raw = kv.second;
            if (std::find(guiKeys().begin(), guiKeys().end(), key) != guiKeys().end()) continue;
            if (std::find(daemonKeys().begin(), daemonKeys().end(), key) == daemonKeys().end()) {
                log(2, "config warning: unknown key " + key + " in " + g.CONFIG_PATH + " — ignored");
                continue;
            }
            size_t b = raw.find_first_not_of(" \t\r\n");
            size_t e = raw.find_last_not_of(" \t\r\n");
            raw = (b == std::string::npos) ? "" : raw.substr(b, e - b + 1);
            if (raw.empty()) continue;
            try {
                values[key] = parseIniValue(key, raw);
            } catch (const ConfigError& exc) {
                errors.push_back(exc.what());
                continue;
            }
            n++;
        }
    }
    if (!errors.empty()) {
        std::string joined;
        for (size_t i = 0; i < errors.size(); ++i) { if (i) joined += "; "; joined += errors[i]; }
        throw ConfigError(joined);
    }
    g.cfg_load_info = std::make_pair(g.CONFIG_PATH, n);
    return values;
}

// --- check_config ---

std::vector<std::string> checkConfig(const std::map<std::string, Value>& v) {
    auto isInt = [](const Value& x) { return is_int(x); };
    auto dbl = [](const Value& x) {
        if (is_float(x)) return as_double(x);
        if (is_int(x)) return (double)as_int(x);
        return 0.0;
    };
    auto at = [&](const std::string& k) -> const Value& { return v.at(k); };
    std::vector<std::string> errors;

    if (!(dbl(at("DPI")) > 0)) errors.push_back("DPI must be > 0 (got " + repr(at("DPI")) + ")");
    if (!(dbl(at("MIN_RATE")) > 0)) errors.push_back("MIN_RATE must be > 0 (got " + repr(at("MIN_RATE")) + ")");
    if (!(dbl(at("MAX_RATE")) >= dbl(at("MIN_RATE"))))
        errors.push_back("MAX_RATE must be >= MIN_RATE (got " + repr(at("MAX_RATE")) + " < " + repr(at("MIN_RATE")) + ")");
    if (!(dbl(at("DEADZONE_IN")) > 0)) errors.push_back("DEADZONE_IN must be > 0 (got " + repr(at("DEADZONE_IN")) + ")");
    else if (!(dbl(at("FULL_IN")) > dbl(at("DEADZONE_IN"))))
        errors.push_back("FULL_IN must be greater than DEADZONE_IN (got " + repr(at("FULL_IN")) + " <= " + repr(at("DEADZONE_IN")) + ")");
    if (!(dbl(at("CURVE")) > 0)) errors.push_back("CURVE must be > 0 (got " + repr(at("CURVE")) + ")");

    if (!is_none(at("DEADZONE_IN_H")) || !is_none(at("FULL_IN_H"))) {
        double h_dz = !is_none(at("DEADZONE_IN_H")) ? dbl(at("DEADZONE_IN_H")) : dbl(at("DEADZONE_IN"));
        double h_full = !is_none(at("FULL_IN_H")) ? dbl(at("FULL_IN_H")) : dbl(at("FULL_IN"));
        std::string dz_name = !is_none(at("DEADZONE_IN_H")) ? "DEADZONE_IN_H" : "DEADZONE_IN";
        std::string full_name = !is_none(at("FULL_IN_H")) ? "FULL_IN_H" : "FULL_IN";
        if (!(h_dz > 0)) errors.push_back(dz_name + " must be > 0 (got " + repr(v_double(h_dz)) + ")");
        else if (!(h_full > h_dz))
            errors.push_back(full_name + " must be greater than " + dz_name + " (got " + repr(v_double(h_full)) +
                             " <= " + repr(v_double(h_dz)) + ")");
    }
    if (!is_none(at("MIN_RATE_H")) && !(dbl(at("MIN_RATE_H")) > 0))
        errors.push_back("MIN_RATE_H must be > 0 (got " + repr(at("MIN_RATE_H")) + ")");
    if (!is_none(at("MIN_RATE_H")) || !is_none(at("MAX_RATE_H"))) {
        double h_min = !is_none(at("MIN_RATE_H")) ? dbl(at("MIN_RATE_H")) : dbl(at("MIN_RATE"));
        double h_max = !is_none(at("MAX_RATE_H")) ? dbl(at("MAX_RATE_H")) : dbl(at("MAX_RATE"));
        std::string max_name = !is_none(at("MAX_RATE_H")) ? "MAX_RATE_H" : "MAX_RATE";
        std::string min_name = !is_none(at("MIN_RATE_H")) ? "MIN_RATE_H" : "MIN_RATE";
        if (!(h_max >= h_min))
            errors.push_back(max_name + " must be >= " + min_name + " (got " + repr(v_double(h_max)) + " < " +
                             repr(v_double(h_min)) + ")");
    }
    if (!is_none(at("CURVE_H")) && !(dbl(at("CURVE_H")) > 0))
        errors.push_back("CURVE_H must be > 0 (got " + repr(at("CURVE_H")) + ")");
    if (!is_none(at("OUT_SMOOTH_H")) && !(0 < dbl(at("OUT_SMOOTH_H")) && dbl(at("OUT_SMOOTH_H")) <= 1))
        errors.push_back("OUT_SMOOTH_H must be in the range (0, 1] (got " + repr(at("OUT_SMOOTH_H")) + ")");
    if (!(0 < dbl(at("OUT_SMOOTH")) && dbl(at("OUT_SMOOTH")) <= 1))
        errors.push_back("OUT_SMOOTH must be in the range (0, 1] (got " + repr(at("OUT_SMOOTH")) + ")");
    if (!isInt(at("SCROLL_BTN")))
        errors.push_back("SCROLL_BTN must be an integer button code (got " + repr(at("SCROLL_BTN")) + ")");
    if (!is_none(at("DISABLED_BTN")) && !isInt(at("DISABLED_BTN")))
        errors.push_back("DISABLED_BTN must be an integer button code or none (got " + repr(at("DISABLED_BTN")) + ")");
    if (!is_none(at("SCROLL_BTN_H")) && !isInt(at("SCROLL_BTN_H")))
        errors.push_back("SCROLL_BTN_H must be an integer button code or none (got " + repr(at("SCROLL_BTN_H")) + ")");
    else if (isInt(at("SCROLL_BTN_H")) && isInt(at("SCROLL_BTN")) && as_int(at("SCROLL_BTN_H")) == as_int(at("SCROLL_BTN")))
        errors.push_back("SCROLL_BTN_H and SCROLL_BTN must be different button codes");
    else if (isInt(at("SCROLL_BTN_H")) && isInt(at("DISABLED_BTN")) &&
             as_int(at("SCROLL_BTN_H")) == as_int(at("DISABLED_BTN")))
        errors.push_back("SCROLL_BTN_H and DISABLED_BTN must be different button codes");
    if (isInt(at("SCROLL_BTN")) && isInt(at("DISABLED_BTN")) && as_int(at("SCROLL_BTN")) == as_int(at("DISABLED_BTN")))
        errors.push_back("SCROLL_BTN and DISABLED_BTN must be different button codes");
    if (!is_bool(at("TOGGLE_SCROLL")))
        errors.push_back("TOGGLE_SCROLL must be a boolean true/false (got " + repr(at("TOGGLE_SCROLL")) + ")");
    if (!is_none(at("TOGGLE_SCROLL_H")) && !is_bool(at("TOGGLE_SCROLL_H")))
        errors.push_back("TOGGLE_SCROLL_H must be a boolean true/false or none (got " + repr(at("TOGGLE_SCROLL_H")) + ")");
    if (!is_bool(at("VERTICAL_H")))
        errors.push_back("VERTICAL_H must be a boolean true/false (got " + repr(at("VERTICAL_H")) + ")");
    if (!is_bool(at("LEFT_CLICK_RESET")))
        errors.push_back("LEFT_CLICK_RESET must be a boolean true/false (got " + repr(at("LEFT_CLICK_RESET")) + ")");
    if (!is_none(at("INVERT_H")) && !is_bool(at("INVERT_H")))
        errors.push_back("INVERT_H must be a boolean true/false or none (got " + repr(at("INVERT_H")) + ")");
    const Value& dm = at("DEVICE_MATCH");
    bool valid_dm = is_none(dm) || is_pair(dm) || (is_str(dm) && as_str(dm).find('/') != std::string::npos);
    if (!valid_dm)
        errors.push_back("DEVICE_MATCH must be a (vendor, product) pair, a device path, or None (got " + repr(dm) + ")");
    if (!is_str(at("NAME_MATCH")))
        errors.push_back("NAME_MATCH must be a string (got " + repr(at("NAME_MATCH")) + ")");
    else if (is_none(dm)) {
        std::string nm = as_str(at("NAME_MATCH"));
        if (nm.find_first_not_of(" \t\r\n") == std::string::npos)
            errors.push_back("NAME_MATCH must be non-empty when DEVICE_MATCH is None");
    }
    if (!(isInt(at("LOG_LEVEL")) && 0 <= as_int(at("LOG_LEVEL")) && as_int(at("LOG_LEVEL")) <= 3))
        errors.push_back("LOG_LEVEL must be an integer in the range 0..3 (got " + repr(at("LOG_LEVEL")) + ")");
    if (!is_bool(at("LATENCY_LOG")))
        errors.push_back("LATENCY_LOG must be a boolean true/false (got " + repr(at("LATENCY_LOG")) + ")");
    if (!is_bool(at("STATE_FILE")))
        errors.push_back("STATE_FILE must be a boolean true/false (got " + repr(at("STATE_FILE")) + ")");
    if (!is_bool(at("DISTANCE_FILE")))
        errors.push_back("DISTANCE_FILE must be a boolean true/false (got " + repr(at("DISTANCE_FILE")) + ")");
    if (!(isInt(at("MAX_BACKUPS")) && as_int(at("MAX_BACKUPS")) >= -1))
        errors.push_back("MAX_BACKUPS must be an integer >= -1 — use -1 (unlimited), 0 (backups disabled) or a positive number of backups to keep (got " +
                         repr(at("MAX_BACKUPS")) + ")");
    return errors;
}

// --- apply_values ---

std::vector<std::tuple<std::string, Value, Value>> applyValues(const std::map<std::string, Value>& v) {
    std::vector<std::tuple<std::string, Value, Value>> changed;
    std::lock_guard<std::mutex> lk(g.lock);
    Value prev_btn = g.values["SCROLL_BTN"];
    Value prev_btn_h = g.values["SCROLL_BTN_H"];
    Value prev_tog = g.values["TOGGLE_SCROLL"];
    Value prev_tog_h = g.values["TOGGLE_SCROLL_H"];
    Value prev_vert_h = g.values["VERTICAL_H"];
    Value prev_disabled = g.values["DISABLED_BTN"];
    bool startup = !g.cfg_stat.has_value();
    for (const auto& key : kDaemonKeys) {
        Value newv = v.at(key);
        if (g.values[key] != newv) changed.emplace_back(key, g.values[key], newv);
        g.values[key] = newv;
    }
    set_log_level((int)getInt("LOG_LEVEL"));  // keep the logger in sync with the applied value
    g.DEADZONE = getDouble("DEADZONE_IN") * getDouble("DPI");
    g.FULL = getDouble("FULL_IN") * getDouble("DPI");
    g.DEADZONE_H = effDouble("DEADZONE_IN_H", "DEADZONE_IN") * getDouble("DPI");
    g.FULL_H = effDouble("FULL_IN_H", "FULL_IN") * getDouble("DPI");
    if (g.values["SCROLL_BTN"] != prev_btn || g.values["SCROLL_BTN_H"] != prev_btn_h
        || g.values["TOGGLE_SCROLL"] != prev_tog || g.values["TOGGLE_SCROLL_H"] != prev_tog_h
        || g.values["VERTICAL_H"] != prev_vert_h
        || g.values["DISABLED_BTN"] != prev_disabled) {
        g.held = false;
        g.held_v = g.held_h = false;
        g.offset = g.h_offset = 0;
        g.acc_notch = 0;
        g.ticker_reset = true;
        g.btn_left_down = false;
        if (g.values["DISABLED_BTN"] != prev_disabled && g.scroll_bypass) {
            g.scroll_bypass = false;
            log(2, "bypass latch cleared by button-key change");
        }
    }
    if (!getBool("STATE_FILE")) cleanupFeed(g.STATE_PATH);
    if (!getBool("DISTANCE_FILE")) cleanupFeed(g.DISTANCE_PATH);
    for (const auto& tup : changed) {
        const std::string& key = std::get<0>(tup);
        const Value& oldv = std::get<1>(tup);
        const Value& newv = std::get<2>(tup);
        if (key == "LATENCY_LOG" && is_bool(newv) && as_bool(newv) && !(is_bool(oldv) && as_bool(oldv))) {
            latResetHold();
            latResetWindows();
        }
    }
    bool modelChanged = false, latEnabledChanged = false;
    for (const auto& tup : changed) {
        const std::string& key = std::get<0>(tup);
        const Value& newv = std::get<2>(tup);
        if (key == "TICK" || key == "OUT_SMOOTH" || key == "MIN_RATE") modelChanged = true;
        if (key == "LATENCY_LOG" && is_bool(newv) && as_bool(newv)) latEnabledChanged = true;
    }
    if (getBool("LATENCY_LOG") && (startup || modelChanged || latEnabledChanged))
        log(0, "latency model: " + latencyModel());
    if (!g.cfg_stat.has_value()) {
        struct stat st;
        if (stat(g.CONFIG_PATH.c_str(), &st) == 0)
            g.cfg_stat = std::make_pair(mtimeNs(st), (int64_t)st.st_size);
    }
    writeStateNolock();
    writeDistanceNolock();
    return changed;
}

// --- _cleanup_feed ---

void cleanupFeed(const std::string& path) {
    std::string d = fs::path(path).parent_path().string();
    std::string base = fs::path(path).filename().string();
    auto warn = [&path](const std::string& msg) {
        double now = monoNow();
        if (now - g.cleanup_feed_warn_ts >= 30.0) {
            g.cleanup_feed_warn_ts = now;
            log(0, "could not clean up feed file " + path + ": " + msg);
        }
    };
    std::error_code ec;
    fs::remove(path, ec);
    if (ec) warn(ec.message());
    if (!d.empty()) {
        std::string prefix = "." + base + ".tmp-";
        std::error_code lec;
        for (const auto& entry : fs::directory_iterator(d, lec)) {
            if (entry.path().filename().string().rfind(prefix, 0) == 0) {
                std::error_code rec;
                fs::remove(entry.path(), rec);
                if (rec) warn(rec.message());
            }
        }
        if (lec) warn(lec.message());
    }
}

// --- state document (JSON, Python json.dump formatting) ---

static std::string buildStateJson(int64_t cfg_mtime_ns) {
    std::string out = "{";
    out += "\"version\": " + json(v_str(g.DAEMON_VERSION)) + ", ";
    out += "\"pid\": " + std::to_string((int64_t)getpid()) + ", ";
    out += "\"config_path\": " + json(v_str(g.CONFIG_PATH)) + ", ";
    out += "\"config_mtime_ns\": " + std::to_string(cfg_mtime_ns) + ", ";
    out += "\"reload_ok\": " + std::string(g.state_reload_ok ? "true" : "false") + ", ";
    out += "\"reload_error\": " + (g.state_reload_error ? json(v_str(*g.state_reload_error)) : std::string("null")) + ", ";
    out += "\"values\": {";
    for (size_t i = 0; i < kDaemonKeys.size(); ++i) {
        const std::string& k = kDaemonKeys[i];
        if (i) out += ", ";
        out += "\"" + k + "\": " + json(g.values.at(k));
    }
    out += "}, ";
    std::vector<std::string> paths;
    for (const auto& kv : g.devices) paths.push_back(kv.first);
    std::sort(paths.begin(), paths.end());
    out += "\"devices_grabbed\": [";
    for (size_t i = 0; i < paths.size(); ++i) {
        const std::string& path = paths[i];
        auto d = g.devices.at(path);
        if (i) out += ", ";
        char vb[16], pb[16];
        std::snprintf(vb, sizeof(vb), "0x%x", d->info().vendor);
        std::snprintf(pb, sizeof(pb), "0x%x", d->info().product);
        out += "{\"path\": " + json(v_str(path)) + ", \"name\": " + json(v_str(d->name())) +
               ", \"vendor\": \"" + std::string(vb) + "\", \"product\": \"" + std::string(pb) + "\"}";
    }
    out += "], ";
    out += "\"active\": " + std::string(g.held ? "true" : "false") + ", ";
    out += "\"bypass\": " + std::string(g.scroll_bypass ? "true" : "false") + ", ";
    out += "\"virtual_device_name\": " + json(v_str(g.VIRTUAL_NAME));
    out += "}";
    return out;
}

static void atomicWrite(const std::string& target, const std::string& content,
                        double& warnTs, const std::string& label) {
    std::string dir = fs::path(target).parent_path().string();
    std::string base = fs::path(target).filename().string();
    std::string tmp = dir.empty() ? std::string(".") + base + ".tmp-" + std::to_string(getpid())
                                   : dir + "/." + base + ".tmp-" + std::to_string(getpid());
    try {
        std::ofstream of(tmp, std::ios::binary | std::ios::trunc);
        if (!of) throw std::runtime_error("cannot open " + tmp);
        of << content;
        of.flush();
        if (!of) throw std::runtime_error("write failed");
        of.close();
        chmod(tmp.c_str(), 0644);
        std::error_code ec;
        fs::rename(tmp, target, ec);
        if (ec) throw std::runtime_error(ec.message());
    } catch (const std::exception& exc) {
        double now = monoNow();
        if (now - warnTs >= 30.0) {
            warnTs = now;
            log(0, "could not write " + label + " " + target + ": " + exc.what());
        }
    }
}

void writeStateNolock() {
    if (!getBool("STATE_FILE") || !g.state_writing) return;
    int64_t cfg_mtime_ns = 0;
    struct stat st;
    if (stat(g.CONFIG_PATH.c_str(), &st) == 0) cfg_mtime_ns = mtimeNs(st);
    atomicWrite(g.STATE_PATH, buildStateJson(cfg_mtime_ns), g.state_write_warn_ts, "state file");
}

void writeState() {
    std::lock_guard<std::mutex> lk(g.lock);
    writeStateNolock();
}

// --- distance document ---

static std::string buildDistanceJson() {
    std::string out = "{";
    out += "\"version\": " + json(v_str(g.DAEMON_VERSION)) + ", ";
    out += "\"pid\": " + std::to_string((int64_t)getpid()) + ", ";
    out += "\"active\": " + std::string(g.held ? "true" : "false") + ", ";
    out += "\"mode\": " + (g.held ? json(v_str(g.mode)) : std::string("null")) + ", ";
    out += "\"distance_in_v\": " + json(v_double(std::abs(g.offset) / getDouble("DPI"))) + ", ";
    out += "\"distance_in_h\": " + json(v_double(std::abs(g.h_offset) / getDouble("DPI"))) + ", ";
    out += "\"rate_nps\": " + json(v_double(g.smooth_rate)) + ", ";
    out += "\"ts\": " + json(v_double(wallNow()));
    out += "}";
    return out;
}

void writeDistanceNolock() {
    if (!getBool("DISTANCE_FILE") || !g.state_writing) return;
    atomicWrite(g.DISTANCE_PATH, buildDistanceJson(), g.distance_write_warn_ts, "distance file");
}

void writeDistance() {
    std::lock_guard<std::mutex> lk(g.lock);
    writeDistanceNolock();
}

// --- latency debug ---

void latResetHold() {
    g.lat.press_ts.reset();
    g.lat.cross_ts.reset();
    g.lat.first_emitted = false;
}

void latInputSample(const InputEvent& ev, double nowMono) {
    double ts = ev.sec + ev.usec * 1e-6;
    if (ts <= 0.0 || !g.lat.input_ok) return;
    double off;
    if (g.lat.ts_offset.has_value()) off = g.lat.ts_offset.value();
    else {
        off = wallNow() - nowMono;
        g.lat.ts_offset = off;
    }
    double d = (nowMono + off) - ts;
    if (d < -5.0 || d > 3600.0) {
        off = wallNow() - nowMono;
        g.lat.ts_offset = off;
        d = (nowMono + off) - ts;
        if (d < -5.0 || d > 3600.0) {
            g.lat.input_ok = false;
            log(0, "latency input metric disabled: kernel event timestamps do not match the wall-clock domain");
            return;
        }
    }
    if (d < 0.0) d = 0.0;
    g.lat.input.push_back(d);
}

// Python round() = round-half-to-even.
static int64_t pyRound(double x) {
    double fl = std::floor(x);
    double frac = x - fl;
    if (std::abs(frac - 0.5) < 1e-9) {
        int64_t ni = (int64_t)fl;
        return (ni % 2 == 0) ? ni : ni + 1;
    }
    return (int64_t)std::round(x);
}

double pct(const std::vector<double>& sortedVals, int p) {
    int64_t n = (int64_t)sortedVals.size();
    int64_t idx = std::min(n - 1, pyRound((n - 1) * p / 100.0));
    return sortedVals[idx];
}

static std::string fmt1(double x) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f", x);
    return buf;
}

std::optional<std::string> latBuildLine() {
    bool active = (!g.lat.input.empty() || !g.lat.press_emit.empty() || !g.lat.crossing_emit.empty())
                  || g.lat.uinput_max > 0.0;
    if (!active) return std::nullopt;
    std::vector<std::string> parts;
    std::vector<double> inp = g.lat.input;
    std::sort(inp.begin(), inp.end());
    if (!inp.empty()) {
        parts.push_back("input p50=" + fmt1(pct(inp, 50) * 1e3) + "ms p95=" + fmt1(pct(inp, 95) * 1e3) +
                        "ms max=" + fmt1(inp.back() * 1e3) + "ms n=" + std::to_string(inp.size()));
    }
    if (!g.lat.periods.empty()) {
        double sum = 0;
        for (double x : g.lat.periods) sum += x;
        parts.push_back("tick period=" + fmt1((sum / (double)g.lat.periods.size()) * 1e3) + "ms overrun_max=" +
                        fmt1(g.lat.overrun_max * 1e3) + "ms overruns=" + std::to_string(g.lat.overruns));
    }
    if (!g.lat.press_emit.empty() || !g.lat.crossing_emit.empty()) {
        std::vector<std::string> seg;
        if (!g.lat.press_emit.empty()) {
            std::vector<double> sp = g.lat.press_emit;
            std::sort(sp.begin(), sp.end());
            seg.push_back("press->emit=" + fmt1(pct(sp, 50) * 1e3) + "ms");
        }
        if (!g.lat.crossing_emit.empty()) {
            std::vector<double> sc = g.lat.crossing_emit;
            std::sort(sc.begin(), sc.end());
            seg.push_back("crossing->emit=" + fmt1(pct(sc, 50) * 1e3) + "ms");
        }
        std::string joined;
        for (size_t i = 0; i < seg.size(); ++i) { if (i) joined += " "; joined += seg[i]; }
        int n = g.lat.press_emit.empty() ? (int)g.lat.crossing_emit.size() : (int)g.lat.press_emit.size();
        parts.push_back(joined + " (n=" + std::to_string(n) + ")");
    }
    if (g.lat.uinput_max > 0.0)
        parts.push_back("uinput_write_max=" + fmt1(g.lat.uinput_max * 1e3) + "ms");
    if (parts.empty()) return std::nullopt;
    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) { if (i) joined += " | "; joined += parts[i]; }
    return "latency: " + joined;
}

void latResetWindows() {
    g.lat.input.clear();
    g.lat.periods.clear();
    g.lat.overrun_max = 0.0;
    g.lat.overruns = 0;
    g.lat.press_emit.clear();
    g.lat.crossing_emit.clear();
    g.lat.uinput_max = 0.0;
}

std::string latencyModel() {
    double T = getDouble("TICK");
    double S = getDouble("OUT_SMOOTH");
    double m = getDouble("MIN_RATE");
    double tau = (S >= 1) ? 0.0 : T / (-std::log(1.0 - S));
    double t63 = T / 2 + tau;
    double t95 = T / 2 + 3 * tau;
    double rate = 0, acc = 0;
    int n = -1;
    for (int i = 1; i <= 50; ++i) {
        rate += (m - rate) * S;
        acc += rate * 120 * T;
        if ((int)acc >= 1) { n = i; break; }
    }
    std::string first;
    {
        char buf[128];
        if (n < 0) {
            std::snprintf(buf, sizeof(buf), ">%.0fms (>50 ticks)", T / 2 * 1e3);
        } else {
            double lo = (T / 2 + (n - 1) * T) * 1e3;
            double hi = (T / 2 + n * T) * 1e3;
            std::snprintf(buf, sizeof(buf), "~%.0f-%.0fms (%d tick%s)", lo, hi, n, n != 1 ? "s" : "");
        }
        first = buf;
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "tick=%.1fms tau=%.1fms -> 63%% response ~%.1fms, 95%% ~%.1fms; first emit after deadzone %s [TICK/OUT_SMOOTH/MIN_RATE]",
                  T * 1e3, tau * 1e3, t63 * 1e3, t95 * 1e3, first.c_str());
    return buf;
}

// --- device selection + matching ---

bool deviceSelected(const std::shared_ptr<IInputDevice>& d) {
    if (d->name().find("veloscroll") != std::string::npos) return false;
    CapSet caps = d->capabilities();
    auto rel = caps.find(ecode::EV_REL);
    if (rel == caps.end() ||
        std::find(rel->second.begin(), rel->second.end(), ecode::REL_X) == rel->second.end())
        return false;
    const Value& dm = g.values["DEVICE_MATCH"];
    if (is_none(dm)) {
        return lower(d->name()).find(lower(as_str(g.values["NAME_MATCH"]))) != std::string::npos;
    }
    if (is_str(dm)) {
        std::error_code ec1, ec2;
        std::string rp1 = fs::canonical(d->path(), ec1);
        std::string rp2 = fs::canonical(as_str(dm), ec2);
        if (ec1) rp1 = d->path();   // realpath returns the path unchanged for a missing component
        if (ec2) rp2 = as_str(dm);
        return rp1 == rp2;
    }
    auto p = as_pair(dm);
    DeviceInfo info = d->info();
    return info.vendor == (int)p.first && info.product == (int)p.second;
}

std::set<std::string> findMatches() {
    std::set<std::string> found;
    std::vector<std::string> paths = g.list_devices_factory();  // a failing scan propagates (supervisor logs "scan failed")
    for (const auto& path : paths) {
        std::shared_ptr<IInputDevice> d;
        try {
            d = g.device_factory(path);
        } catch (const std::exception&) {
            continue;
        }
        if (!d) continue;
        try {
            if (deviceSelected(d)) found.insert(path);
        } catch (const std::exception&) {
            continue;
        }
        try { d->close(); } catch (const std::exception&) {}
    }
    return found;
}

// --- _maybe_reload_config ---

void maybeReloadConfig() {
    struct stat st;
    if (stat(g.CONFIG_PATH.c_str(), &st) != 0) {
        if (g.cfg_stat.has_value()) {
            log(2, "config file missing — keeping current values");
            g.cfg_stat.reset();
        }
        return;
    }
    auto cur = std::make_pair(mtimeNs(st), (int64_t)st.st_size);
    if (g.cfg_stat.has_value() && g.cfg_stat.value() == cur) return;
    g.cfg_stat = cur;  // update before parsing: a rejected parse is not retried until the file changes again
    std::map<std::string, Value> values;
    try {
        values = loadConfig();
    } catch (const ConfigError& exc) {
        log(2, "config reload rejected, keeping current values: " + std::string(exc.what()));
        g.state_reload_ok = false;
        g.state_reload_error = exc.what();
        writeState();
        return;
    }
    std::vector<std::string> errors = checkConfig(values);
    if (!errors.empty()) {
        std::string joined;
        for (size_t i = 0; i < errors.size(); ++i) { if (i) joined += "; "; joined += errors[i]; }
        log(2, "config reload rejected, keeping current values: " + joined);
        g.state_reload_ok = false;
        g.state_reload_error = joined;
        writeState();
        return;
    }
    g.state_reload_ok = true;
    g.state_reload_error.reset();
    auto changed = applyValues(values);
    if (!changed.empty()) {
        std::string s;
        for (size_t i = 0; i < changed.size(); ++i) {
            if (i) s += ", ";
            s += std::get<0>(changed[i]) + " " + repr(std::get<1>(changed[i])) + "->" +
                 repr(std::get<2>(changed[i]));
        }
        log(2, "config reloaded: " + s);
    }
}

// --- startup (the module-level config block; exits(1) on config error) ---

void startup() {
    std::map<std::string, Value> values;
    try {
        values = loadConfig();
    } catch (const ConfigError& exc) {
        log(0, "config error: " + std::string(exc.what()));
        std::exit(1);
    }
    std::vector<std::string> errors = checkConfig(values);
    for (const auto& msg : errors) log(0, "config error: " + msg);
    if (!errors.empty()) std::exit(1);
    applyValues(values);
    if (g.cfg_load_info.has_value())
        log(1, "config loaded from " + g.cfg_load_info->first + " (" +
               std::to_string(g.cfg_load_info->second) + " override(s))");
}

} // namespace veloscroll
