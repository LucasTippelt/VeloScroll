// Unit tier: checkConfig() validation over full value dicts (base = defaults) — port of test_check_config.py.
#include "testutil.h"

using namespace veloscroll;
using vstest::DaemonTest;

namespace {
std::map<std::string, Value> patch(const std::map<std::string, Value>& overrides) {
    std::map<std::string, Value> v = defaults();
    for (auto& [k, val] : overrides) v[k] = val;
    return v;
}

bool hasNeedle(const std::vector<std::string>& errors, const std::string& needle) {
    for (auto& e : errors)
        if (e.find(needle) != std::string::npos) return true;
    return false;
}
}  // namespace

TEST_F(DaemonTest, defaults_are_valid) {
    EXPECT_TRUE(checkConfig(defaults()).empty());
}

TEST_F(DaemonTest, invalid_values) {
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"dpi zero", {{"DPI", v_int(0)}}, "DPI must be > 0"},
        {"min_rate zero", {{"MIN_RATE", v_int(0)}}, "MIN_RATE must be > 0"},
        {"max below min", {{"MAX_RATE", v_double(3.0)}, {"MIN_RATE", v_double(4.0)}}, "MAX_RATE must be >= MIN_RATE"},
        {"deadzone zero", {{"DEADZONE_IN", v_int(0)}}, "DEADZONE_IN must be > 0"},
        {"full equals deadzone", {{"FULL_IN", v_double(0.5)}, {"DEADZONE_IN", v_double(0.5)}},
         "FULL_IN must be greater than DEADZONE_IN"},
        {"curve zero", {{"CURVE", v_int(0)}}, "CURVE must be > 0"},
        {"out_smooth zero", {{"OUT_SMOOTH", v_int(0)}}, "OUT_SMOOTH must be in the range (0, 1]"},
        {"out_smooth above one", {{"OUT_SMOOTH", v_double(1.5)}}, "OUT_SMOOTH must be in the range (0, 1]"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name << ": " << errors.size() << " errors";
    }
}

TEST_F(DaemonTest, boundary_values_valid) {
    struct { const char* name; std::map<std::string, Value> patch; } cases[] = {
        {"max equals min ok", {{"MAX_RATE", v_double(4.0)}}},
        {"out_smooth one ok", {{"OUT_SMOOTH", v_double(1.0)}}},
        {"max_backups unlimited ok", {{"MAX_BACKUPS", v_int(-1)}}},
        {"max_backups disabled ok", {{"MAX_BACKUPS", v_int(0)}}},
        {"max_backups default ok", {{"MAX_BACKUPS", v_int(5)}}},
        {"left_click_reset false ok", {{"LEFT_CLICK_RESET", v_bool(false)}}},
        {"invert_h set ok", {{"INVERT_H", v_bool(true)}}},
    };
    for (auto& c : cases) {
        EXPECT_TRUE(checkConfig(patch(c.patch)).empty()) << c.name;
    }
}

TEST_F(DaemonTest, max_backups_type) {
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"max_backups below -1", {{"MAX_BACKUPS", v_int(-2)}}, "MAX_BACKUPS must be an integer"},
        {"max_backups float rejected", {{"MAX_BACKUPS", v_double(5.0)}}, "MAX_BACKUPS must be an integer"},
        {"max_backups bool-as-int rejected", {{"MAX_BACKUPS", v_bool(true)}}, "MAX_BACKUPS must be an integer"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name;
    }
}

TEST_F(DaemonTest, h_fallback_invalid) {
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"only full_h below vertical dz", {{"FULL_IN_H", v_double(0.01)}}, "FULL_IN_H must be greater than DEADZONE_IN"},
        {"only deadzone_h zero", {{"DEADZONE_IN_H", v_int(0)}}, "DEADZONE_IN_H must be > 0"},
        {"both h: full below dz", {{"DEADZONE_IN_H", v_double(0.4)}, {"FULL_IN_H", v_double(0.2)}},
         "FULL_IN_H must be greater than DEADZONE_IN_H"},
        {"min_rate_h zero", {{"MIN_RATE_H", v_int(0)}}, "MIN_RATE_H must be > 0"},
        {"max_rate_h below vertical min", {{"MAX_RATE_H", v_double(2.0)}, {"MIN_RATE", v_double(4.0)}},
         "MAX_RATE_H must be >= MIN_RATE"},
        {"curve_h zero", {{"CURVE_H", v_int(0)}}, "CURVE_H must be > 0"},
        {"out_smooth_h zero", {{"OUT_SMOOTH_H", v_int(0)}}, "OUT_SMOOTH_H must be in the range (0, 1]"},
        {"out_smooth_h above one", {{"OUT_SMOOTH_H", v_double(2.0)}}, "OUT_SMOOTH_H must be in the range (0, 1]"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name;
    }
}

TEST_F(DaemonTest, h_fallback_valid) {
    struct { const char* name; std::map<std::string, Value> patch; } cases[] = {
        {"only full_h above vertical dz ok", {{"FULL_IN_H", v_double(3.0)}}},
        {"min_rate_h only ok", {{"MIN_RATE_H", v_double(5.0)}}},
        {"h rates consistent", {{"MIN_RATE_H", v_double(4.0)}, {"MAX_RATE_H", v_double(100.0)}}},
    };
    for (auto& c : cases) {
        EXPECT_TRUE(checkConfig(patch(c.patch)).empty()) << c.name;
    }
}

TEST_F(DaemonTest, button_identity) {
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"h equals main", {{"SCROLL_BTN_H", v_int(275)}}, "SCROLL_BTN_H and SCROLL_BTN must be different"},
        {"disabled equals main", {{"DISABLED_BTN", v_int(275)}}, "SCROLL_BTN and DISABLED_BTN must be different"},
        {"h equals disabled", {{"SCROLL_BTN_H", v_int(276)}, {"DISABLED_BTN", v_int(276)}},
         "SCROLL_BTN_H and DISABLED_BTN must be different"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name;
    }
}

TEST_F(DaemonTest, type_checks) {
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"scroll_btn not int", {{"SCROLL_BTN", v_str("BTN_SIDE")}}, "SCROLL_BTN must be an integer button code"},
        {"disabled_btn not int", {{"DISABLED_BTN", v_double(1.5)}}, "DISABLED_BTN must be an integer button code or none"},
        {"h_btn not int", {{"SCROLL_BTN_H", v_str("x")}}, "SCROLL_BTN_H must be an integer button code or none"},
        {"toggle bool-as-int rejected", {{"TOGGLE_SCROLL", v_int(1)}}, "TOGGLE_SCROLL must be a boolean"},
        {"vertical_h bool-as-int rejected", {{"VERTICAL_H", v_int(0)}}, "VERTICAL_H must be a boolean"},
        {"toggle_h not bool", {{"TOGGLE_SCROLL_H", v_int(2)}}, "TOGGLE_SCROLL_H must be a boolean true/false or none"},
        {"invert_h not bool", {{"INVERT_H", v_int(2)}}, "INVERT_H must be a boolean true/false or none"},
        {"left_click_reset bool-as-int rejected", {{"LEFT_CLICK_RESET", v_int(1)}}, "LEFT_CLICK_RESET must be a boolean"},
        {"latency_log int rejected", {{"LATENCY_LOG", v_int(1)}}, "LATENCY_LOG must be a boolean"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name;
    }
}

TEST_F(DaemonTest, device_match_valid_forms) {
    struct { const char* name; std::map<std::string, Value> patch; } cases[] = {
        {"dm pair ok", {{"DEVICE_MATCH", v_pair(1133, 49284)}}},
        {"dm path ok", {{"DEVICE_MATCH", v_str("/dev/input/by-id/usb-x")}}},
        {"empty name ok when dm set", {{"NAME_MATCH", v_str("")}, {"DEVICE_MATCH", v_pair(1, 2)}}},
    };
    for (auto& c : cases) {
        EXPECT_TRUE(checkConfig(patch(c.patch)).empty()) << c.name;
    }
}

TEST_F(DaemonTest, device_match_invalid_forms) {
    // Note: the Python "dm single-element tuple" case (a 1-tuple) has no C++ Value equivalent —
    // a pair is always 2-element — so it is not ported.
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"dm string without slash", {{"DEVICE_MATCH", v_str("usb-foo")}}, "DEVICE_MATCH must be a"},
        {"empty name with dm None", {{"NAME_MATCH", v_str("   ")}}, "NAME_MATCH must be non-empty when DEVICE_MATCH is None"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name;
    }
}

TEST_F(DaemonTest, log_level_type) {
    struct { const char* name; std::map<std::string, Value> patch; const char* needle; } cases[] = {
        {"log_level out of range", {{"LOG_LEVEL", v_int(4)}}, "LOG_LEVEL must be an integer"},
        {"log_level not int", {{"LOG_LEVEL", v_str("2")}}, "LOG_LEVEL must be an integer"},
    };
    for (auto& c : cases) {
        auto errors = checkConfig(patch(c.patch));
        EXPECT_TRUE(hasNeedle(errors, c.needle)) << c.name;
    }
}
