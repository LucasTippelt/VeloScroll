// E2E startup matrix: run the veloscroll-probe subprocess with different VELOSCROLL_CONFIG files
// and assert the effective key values — port of test_startup_matrix.py. The probe prints
// `VALUES <json>` after the real startup block (load/check/apply), exercising the exact path a
// user hits on service start — including fail-fast exit(1) on broken configs.
#include "testutil.h"

#include <sys/wait.h>

using namespace veloscroll;
using vstest::DaemonTest;

namespace {
std::string tmpPath(const std::string& name) {
    static int counter = 0;
    return "/tmp/veloscroll-" + name + "-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
}

struct ProbeResult {
    int rc;
    std::string out;
};

ProbeResult runProbe(const std::string& cfgPath, const std::string& cfgContent) {
    if (!cfgContent.empty()) {
        std::ofstream f(cfgPath);
        f << cfgContent;
        f.close();
    }
    ::setenv("VELOSCROLL_CONFIG", cfgPath.c_str(), 1);
    std::string cmd = std::string("\"") + VELOSCROLL_PROBE_PATH + "\" 2>&1";
    FILE* pipe = ::popen(cmd.c_str(), "r");
    std::string out;
    if (pipe) {
        char buf[4096];
        while (std::fgets(buf, sizeof(buf), pipe)) out += buf;
    }
    int status = pipe ? ::pclose(pipe) : -1;
    int rc = (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
    return {rc, out};
}
}  // namespace

TEST_F(DaemonTest, missing_file_pure_defaults) {
    std::string p = tmpPath("startup1");
    ::remove(p.c_str());  // path never created
    ProbeResult r = runProbe(p, "");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"NAME_MATCH\": \"Fallback\""), std::string::npos);
    EXPECT_NE(r.out.find("\"CURVE\": 0.5"), std::string::npos);
    EXPECT_NE(r.out.find("\"DPI\": 1600.0"), std::string::npos);
    EXPECT_EQ(r.out.find("config loaded from"), std::string::npos);
}

TEST_F(DaemonTest, partial_overlay_and_override_count) {
    std::string p = tmpPath("startup2");
    ProbeResult r = runProbe(p, "[veloscroll]\nNAME_MATCH = MyMouse\nCURVE = 0.75\nDPI = 800\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"NAME_MATCH\": \"MyMouse\""), std::string::npos);
    EXPECT_NE(r.out.find("\"CURVE\": 0.75"), std::string::npos);
    EXPECT_NE(r.out.find("\"DPI\": 800.0"), std::string::npos);
    EXPECT_NE(r.out.find("config loaded from " + p + " (3 override(s))"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, malformed_value_exits_1) {
    std::string p = tmpPath("startup3");
    ProbeResult r = runProbe(p, "[veloscroll]\nCURVE = abc\n");
    EXPECT_EQ(r.rc, 1);
    EXPECT_NE(r.out.find("config error: CURVE in " + p + ": expected a number (got 'abc')"), std::string::npos);
    EXPECT_EQ(r.out.find("VALUES "), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, range_violation_from_check_config) {
    std::string p = tmpPath("startup4");
    ProbeResult r = runProbe(p, "[veloscroll]\nOUT_SMOOTH = 2\n");
    EXPECT_EQ(r.rc, 1);
    EXPECT_NE(r.out.find("config error: OUT_SMOOTH must be in the range (0, 1] (got 2.0)"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, unknown_key_and_section_warn_but_start) {
    std::string p = tmpPath("startup5");
    ProbeResult r = runProbe(p, "[other]\nX = 1\n[veloscroll]\nFOO = 1\nCURVE = 0.7\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"CURVE\": 0.7"), std::string::npos);
    EXPECT_NE(r.out.find("config warning: unknown section [other]"), std::string::npos);
    EXPECT_NE(r.out.find("config warning: unknown key FOO"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, device_match_hex_pair) {
    std::string p = tmpPath("startup6");
    ProbeResult r = runProbe(p, "[veloscroll]\nDEVICE_MATCH = 0x46d, 0xc084\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"DEVICE_MATCH\": [1133, 49284]"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, device_match_decimal_pair) {
    std::string p = tmpPath("startup7");
    ProbeResult r = runProbe(p, "[veloscroll]\nDEVICE_MATCH = 1133, 49284\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"DEVICE_MATCH\": [1133, 49284]"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, device_match_path_string) {
    std::string p = tmpPath("startup8");
    std::string path = "/dev/input/by-id/usb-Logitech_Mouse-event-mouse";
    ProbeResult r = runProbe(p, "[veloscroll]\nDEVICE_MATCH = " + path + "\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"DEVICE_MATCH\": \"" + path + "\""), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, device_match_none_falls_back_to_name_match) {
    std::string p = tmpPath("startup9");
    ProbeResult r = runProbe(p, "[veloscroll]\nDEVICE_MATCH = none\nNAME_MATCH = Fallback\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"DEVICE_MATCH\": null"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, device_match_bare_number_rejected) {
    std::string p = tmpPath("startup10");
    ProbeResult r = runProbe(p, "[veloscroll]\nDEVICE_MATCH = 123\n");
    EXPECT_EQ(r.rc, 1);
    EXPECT_NE(r.out.find("config error: DEVICE_MATCH in " + p + ": expected vendor product pair or path"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, button_symbol_decimal_and_none) {
    std::string p = tmpPath("startup11");
    ProbeResult r = runProbe(p, "[veloscroll]\nSCROLL_BTN = BTN_EXTRA\nSCROLL_BTN_H = 275\nDISABLED_BTN = none\n");
    EXPECT_EQ(r.rc, 0) << r.out;
    EXPECT_NE(r.out.find("\"SCROLL_BTN\": 276"), std::string::npos);
    EXPECT_NE(r.out.find("\"SCROLL_BTN_H\": 275"), std::string::npos);
    EXPECT_NE(r.out.find("\"DISABLED_BTN\": null"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, scroll_btn_none_rejected) {
    std::string p = tmpPath("startup12");
    ProbeResult r = runProbe(p, "[veloscroll]\nSCROLL_BTN = none\n");
    EXPECT_EQ(r.rc, 1);
    EXPECT_NE(r.out.find("config error: SCROLL_BTN in " + p + ": 'none' is not allowed"), std::string::npos);
    ::remove(p.c_str());
}

TEST_F(DaemonTest, malformed_ini_structure_exits_1) {
    std::string p = tmpPath("startup13");
    ProbeResult r = runProbe(p, "CURVE = 0.5\n");  // no section header
    EXPECT_EQ(r.rc, 1);
    EXPECT_NE(r.out.find("config error: malformed INI in " + p + ":"), std::string::npos);
    ::remove(p.c_str());
}
