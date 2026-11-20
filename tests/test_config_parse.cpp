// Unit tier: config.ini parsing (parseIniValue) and loadConfig() — port of test_config_parse.py.
#include "testutil.h"

#include <fstream>

using namespace veloscroll;
using vstest::DaemonTest;

namespace {
std::string tmpIni(const std::string& name, const std::string& content) {
    static int counter = 0;
    std::string p = "/tmp/veloscroll-test-" + name + "-" + std::to_string(::getpid()) + "-" +
                    std::to_string(counter++);
    std::ofstream f(p);
    f << content;
    f.close();
    return p;
}
}  // namespace

// ---------------- parseIniValue, per key family ----------------

TEST_F(DaemonTest, name_match_passthrough) {
    const char* raws[] = {"Fallback", "Logitech PRO X", "  spaced name  ", ""};
    for (const char* raw : raws) EXPECT_EQ(parseIniValue("NAME_MATCH", raw), v_str(raw));
}

TEST_F(DaemonTest, device_match_valid) {
    struct { const char* raw; Value want; } cases[] = {
        {"0x46d, 0xc084", v_pair(1133, 49284)},
        {"1133 16531", v_pair(1133, 16531)},
        {"0x46D, 0xC084", v_pair(1133, 49284)},
        {"1133, 16531", v_pair(1133, 16531)},
        {"/dev/input/by-id/usb-test-event-mouse", v_str("/dev/input/by-id/usb-test-event-mouse")},
        {"none", v_none()},
    };
    for (auto& c : cases) EXPECT_EQ(parseIniValue("DEVICE_MATCH", c.raw), c.want);
}

TEST_F(DaemonTest, device_match_invalid) {
    const char* raws[] = {"1234", "abc def", "0x46d c084", "0x46d 0xc084 extra"};
    for (const char* raw : raws) EXPECT_THROW(parseIniValue("DEVICE_MATCH", raw), ConfigError);
}

TEST_F(DaemonTest, button_keys_valid) {
    EXPECT_EQ(parseIniValue("SCROLL_BTN", "BTN_SIDE"), v_int(ecode::BTN_SIDE));
    EXPECT_EQ(parseIniValue("SCROLL_BTN_H", "BTN_EXTRA"), v_int(ecode::BTN_EXTRA));
    EXPECT_EQ(parseIniValue("DISABLED_BTN", "279"), v_int(279));
    EXPECT_EQ(parseIniValue("DISABLED_BTN", "none"), v_none());
    EXPECT_EQ(parseIniValue("SCROLL_BTN_H", "none"), v_none());
}

TEST_F(DaemonTest, button_keys_invalid) {
    EXPECT_THROW(parseIniValue("SCROLL_BTN", "none"), ConfigError);
    EXPECT_THROW(parseIniValue("SCROLL_BTN", "NOT_A_BUTTON"), ConfigError);
    EXPECT_THROW(parseIniValue("DISABLED_BTN", "12.5"), ConfigError);
}

TEST_F(DaemonTest, booleans_valid) {
    struct { const char* key, *raw; bool want; } cases[] = {
        {"INVERT", "true", true}, {"INVERT", "YES", true}, {"INVERT", "on", true}, {"INVERT", "1", true},
        {"LATENCY_LOG", "false", false}, {"TOGGLE_SCROLL", "No", false}, {"TOGGLE_SCROLL", "off", false},
        {"TOGGLE_SCROLL", "0", false}, {"VERTICAL_H", "True", true},
        {"LEFT_CLICK_RESET", "true", true}, {"LEFT_CLICK_RESET", "off", false},
    };
    for (auto& c : cases) EXPECT_EQ(parseIniValue(c.key, c.raw), v_bool(c.want));
}

TEST_F(DaemonTest, booleans_invalid) {
    EXPECT_THROW(parseIniValue("INVERT", "banana"), ConfigError);
    EXPECT_THROW(parseIniValue("LATENCY_LOG", ""), ConfigError);
    EXPECT_THROW(parseIniValue("TOGGLE_SCROLL", "2"), ConfigError);
    EXPECT_THROW(parseIniValue("LEFT_CLICK_RESET", "none"), ConfigError);
}

TEST_F(DaemonTest, toggle_scroll_h) {
    EXPECT_EQ(parseIniValue("TOGGLE_SCROLL_H", "none"), v_none());
    EXPECT_EQ(parseIniValue("TOGGLE_SCROLL_H", "true"), v_bool(true));
    EXPECT_EQ(parseIniValue("TOGGLE_SCROLL_H", "false"), v_bool(false));
}

TEST_F(DaemonTest, invert_h) {
    EXPECT_EQ(parseIniValue("INVERT_H", "none"), v_none());
    EXPECT_EQ(parseIniValue("INVERT_H", "NONE"), v_none());
    EXPECT_EQ(parseIniValue("INVERT_H", "true"), v_bool(true));
    EXPECT_EQ(parseIniValue("INVERT_H", "false"), v_bool(false));
}

TEST_F(DaemonTest, invert_h_invalid) {
    EXPECT_THROW(parseIniValue("INVERT_H", "banana"), ConfigError);
    EXPECT_THROW(parseIniValue("INVERT_H", ""), ConfigError);
    EXPECT_THROW(parseIniValue("INVERT_H", "2"), ConfigError);
}

TEST_F(DaemonTest, log_level_valid) {
    EXPECT_EQ(parseIniValue("LOG_LEVEL", "0"), v_int(0));
    EXPECT_EQ(parseIniValue("LOG_LEVEL", "3"), v_int(3));
}

TEST_F(DaemonTest, log_level_invalid) {
    EXPECT_THROW(parseIniValue("LOG_LEVEL", "-1"), ConfigError);
    EXPECT_THROW(parseIniValue("LOG_LEVEL", "4"), ConfigError);
    EXPECT_THROW(parseIniValue("LOG_LEVEL", "2.5"), ConfigError);
    EXPECT_THROW(parseIniValue("LOG_LEVEL", "x"), ConfigError);
}

TEST_F(DaemonTest, h_float_keys) {
    const char* keys[] = {"DEADZONE_IN_H", "FULL_IN_H", "MIN_RATE_H", "MAX_RATE_H", "CURVE_H", "OUT_SMOOTH_H"};
    for (const char* key : keys) {
        EXPECT_EQ(parseIniValue(key, "none"), v_none());
        EXPECT_EQ(parseIniValue(key, "1.5"), v_double(1.5));
        EXPECT_THROW(parseIniValue(key, "abc"), ConfigError);
    }
}

TEST_F(DaemonTest, plain_floats) {
    struct { const char* key, *raw; double want; } cases[] = {
        {"DPI", "800", 800.0}, {"DEADZONE_IN", "0.35", 0.35}, {"FULL_IN", "2.5", 2.5},
        {"MAX_RATE", "130", 130.0}, {"MIN_RATE", "4.0", 4.0}, {"CURVE", "0.7", 0.7},
        {"OUT_SMOOTH", "0.8", 0.8}, {"TICK", "0.004", 0.004},
    };
    for (auto& c : cases) EXPECT_EQ(parseIniValue(c.key, c.raw), v_double(c.want));
}

TEST_F(DaemonTest, plain_floats_invalid) {
    EXPECT_THROW(parseIniValue("DPI", "abc"), ConfigError);
    EXPECT_THROW(parseIniValue("TICK", ""), ConfigError);
    EXPECT_THROW(parseIniValue("MAX_RATE", "1.2.3"), ConfigError);
}

TEST_F(DaemonTest, max_backups_valid) {
    EXPECT_EQ(parseIniValue("MAX_BACKUPS", "5"), v_int(5));
    EXPECT_EQ(parseIniValue("MAX_BACKUPS", "-1"), v_int(-1));
    EXPECT_EQ(parseIniValue("MAX_BACKUPS", "0"), v_int(0));
}

TEST_F(DaemonTest, max_backups_invalid_names_all_forms) {
    const char* raws[] = {"-2", "abc", "1.5"};
    for (const char* raw : raws) {
        try {
            parseIniValue("MAX_BACKUPS", raw);
            FAIL() << "expected ConfigError for " << raw;
        } catch (const ConfigError& exc) {
            std::string msg = exc.what();
            EXPECT_NE(msg.find("-1"), std::string::npos);
            EXPECT_NE(msg.find("0"), std::string::npos);
        }
    }
}

// ---------------- loadConfig() (tmp files) ----------------

TEST_F(DaemonTest, load_missing_file_pure_defaults) {
    g.CONFIG_PATH = "/tmp/veloscroll-test-absent-" + std::to_string(::getpid()) + ".ini";
    EXPECT_EQ(loadConfig(), defaults());
    EXPECT_FALSE(g.cfg_load_info.has_value());
}

TEST_F(DaemonTest, load_empty_value_keeps_default) {
    std::string p = tmpIni("empty", "[veloscroll]\nCURVE =\n");
    g.CONFIG_PATH = p;
    auto values = loadConfig();
    EXPECT_EQ(values.at("CURVE"), defaults().at("CURVE"));
    ASSERT_TRUE(g.cfg_load_info.has_value());
    EXPECT_EQ(g.cfg_load_info->first, p);
    EXPECT_EQ(g.cfg_load_info->second, 0);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, load_unknown_section_and_key_warn_but_apply) {
    std::string p = tmpIni("warn", "[veloscroll]\nCURVE = 0.6\nBOGUS_KEY = 1\n[other]\nx = 1\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    auto values = loadConfig();
    EXPECT_EQ(values.at("CURVE"), v_double(0.6));
    std::string out = cap.get();
    EXPECT_NE(out.find("unknown key BOGUS_KEY in " + p), std::string::npos);
    EXPECT_NE(out.find("unknown section [other]"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, load_gui_owned_keys_silently_ignored) {
    std::string p = tmpIni("gui",
                           "[veloscroll]\nCURVE = 0.6\nSTARTUP_TAB = Presets\nTRAY_LED = True\n"
                           "GHOST_CURSOR = False\nCURSOR_READOUT = True\n");
    g.CONFIG_PATH = p;
    vstest::StdoutCapture cap;
    auto values = loadConfig();
    EXPECT_EQ(values.at("CURVE"), v_double(0.6));
    EXPECT_EQ(cap.get().find("unknown key"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, load_malformed_ini_structure) {
    std::string p = tmpIni("malformed", "CURVE = 0.7\nno section header here\n");
    g.CONFIG_PATH = p;
    try {
        loadConfig();
        FAIL() << "expected ConfigError";
    } catch (const ConfigError& exc) {
        EXPECT_NE(std::string(exc.what()).find("malformed INI"), std::string::npos);
    }
    ::remove(p.c_str());
}

TEST_F(DaemonTest, load_two_bad_keys_single_error) {
    std::string p = tmpIni("twobad", "[veloscroll]\nCURVE = abc\nDPI = xyz\n");
    g.CONFIG_PATH = p;
    try {
        loadConfig();
        FAIL() << "expected ConfigError";
    } catch (const ConfigError& exc) {
        std::string msg = exc.what();
        EXPECT_NE(msg.find("CURVE"), std::string::npos);
        EXPECT_NE(msg.find("DPI"), std::string::npos);
    }
    ::remove(p.c_str());
}
