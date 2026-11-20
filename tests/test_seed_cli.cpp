// E2E seed CLI entry point: run veloscroll-seed's run() in-process. Port of tests/test_seed_cli.py.
// The heavy backend logic is covered by tests/test_seed_backend.cpp; here we pin the entry-point
// wiring — root refusal, discovery-failure surfacing, unsupported-DE_WM rejection, and arg
// parsing — without needing a real mouse or KWin session.
#include "seed_test.h"

using namespace veloscroll::seed;
using veloscroll::g;
using veloscroll::Value;
using vstest::seed::SeedTest;

TEST_F(SeedTest, cli_root_refusal) {
    geteuidFn = []() { return 0; };
    vstest::StderrCapture cap;
    int rc = run({});
    EXPECT_EQ(rc, 1);
    EXPECT_EQ(cap.get().rfind("veloscroll-seed: refusing to run as root", 0), 0u);
}

TEST_F(SeedTest, cli_discovery_failure_is_surfaced) {
    geteuidFn = []() { return 1000; };
    discoverFn = [](const Value&, const std::string&, const std::optional<std::string>&) -> RealDevice {
        throw SeedError("no mouse matched the current configuration (NAME_MATCH='Fallback')");
    };
    vstest::StderrCapture cap;
    int rc = run({});
    EXPECT_EQ(rc, 1);
    EXPECT_NE(cap.get().find("veloscroll-seed: no mouse matched the current configuration"), std::string::npos);
}

TEST_F(SeedTest, cli_unsupported_de_wm_rejected) {
    geteuidFn = []() { return 1000; };
    discoverFn = [](const Value&, const std::string&, const std::optional<std::string>&) {
        return RealDevice{"Test Mouse", 0x12d, 0x3456, 0, "/dev/input/event9"};
    };
    g.DE_WM = "gnome-shell";
    vstest::StderrCapture cap;
    int rc = run({});
    EXPECT_EQ(rc, 1);
    EXPECT_NE(cap.get().find("veloscroll-seed: unsupported DE_WM 'gnome-shell' — supported values: 'kde-plasma'"),
              std::string::npos);
}

TEST_F(SeedTest, cli_argparse_rejects_unknown_flag) {
    geteuidFn = []() { return 1000; };
    vstest::StderrCapture cap;
    int rc = run({"--bogus"});
    EXPECT_EQ(rc, 2);
    EXPECT_NE(cap.get().find("unrecognized arguments: --bogus"), std::string::npos);
}
