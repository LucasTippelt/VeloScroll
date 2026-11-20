// Unit tier: veloscroll-seed backend functions (KdePlasmaBackend + discovery), no subprocesses.
// Port of tests/test_seed_backend.py. D-Bus is faked at the runCmdFn/whichFn level; kcminputrc
// lives in a tmp XDG_CONFIG_HOME. The fixture removes DBUS_SESSION_BUS_ADDRESS so liveApply takes
// its skip path unless a test sets it up deliberately via dbusHarness().
#include "seed_test.h"

using namespace veloscroll::seed;
using veloscroll::g;
using veloscroll::Value;
using veloscroll::v_pair;
using veloscroll::v_none;
using veloscroll::IniParser;
using veloscroll::IniFile;
using vstest::seed::SeedTest;
using vstest::seed::cand;
using vstest::seed::fakeRealDevice;
using vstest::seed::SRC;
using vstest::seed::TARGET_SEC;
using vstest::seed::FULL_OPTIONS;

// ---------------- usbIds ----------------

TEST_F(SeedTest, usb_ids_valid) {
    EXPECT_EQ(usbIds("3/46d/4093/1"), std::make_tuple(0x46d, 0x4093, 1));
    EXPECT_EQ(usbIds("3/1234/5678/2"), std::make_tuple(0x1234, 0x5678, 2));
}

TEST_F(SeedTest, usb_ids_rejects) {
    const char* raws[] = {"", "3/46d/4093", "3/46d/4093/1/x", "1/46d/4093/1", "3/0/4093/1",
                          "3/46d/0/1", "3/z/4093/1"};
    for (const char* raw : raws)
        EXPECT_FALSE(usbIds(raw).has_value()) << raw;
}

// ---------------- discoverRealMouse ----------------

TEST_F(SeedTest, discover_no_match) {
    scanDevicesFn = []() { return std::vector<Candidate>{cand("Some Other Mouse", "/dev/input/event7",
                                                              std::make_tuple(0x1234, 0x5678, 1))}; };
    try {
        discoverRealMouse(v_pair(0x46d, 0xc084), "Fallback", std::nullopt);
        FAIL() << "expected SeedError";
    } catch (const SeedError& e) {
        EXPECT_NE(std::string(e.what()).find("no matching real mouse found"), std::string::npos);
    }
}

TEST_F(SeedTest, discover_multiple_without_group_lists_names) {
    scanDevicesFn = []() {
        return std::vector<Candidate>{cand("Mouse A", "/dev/input/event1"),
                                      cand("Mouse B", "/dev/input/event2")};
    };
    try {
        discoverRealMouse(v_pair(0x46d, 0xc084), "Fallback", std::nullopt);
        FAIL() << "expected SeedError";
    } catch (const SeedError& e) {
        std::string msg = e.what();
        EXPECT_NE(msg.find("multiple candidate devices found"), std::string::npos);
        EXPECT_NE(msg.find("Mouse A"), std::string::npos);
        EXPECT_NE(msg.find("Mouse B"), std::string::npos);
    }
}

TEST_F(SeedTest, discover_tiebreak_prefers_existing_kcminput_group) {
    scanDevicesFn = []() {
        return std::vector<Candidate>{cand("Logitech PRO X", "/dev/input/event1"),
                                      cand("Logitech PRO X Clone", "/dev/input/event2")};
    };
    writeKcminputrc("[Libinput][1133][49284][Logitech PRO X]\nPointerAcceleration=-0.4\n");
    auto real = discoverRealMouse(v_pair(0x46d, 0xc084), "Fallback", std::nullopt);
    EXPECT_EQ(real.name, "Logitech PRO X");
    EXPECT_EQ(real.node, "/dev/input/event1");
}

TEST_F(SeedTest, discover_single_without_usb_ids) {
    scanDevicesFn = []() { return std::vector<Candidate>{cand("Fallback", "/dev/input/event7", std::nullopt)}; };
    try {
        discoverRealMouse(v_none(), "Fallback", std::nullopt);
        FAIL() << "expected SeedError";
    } catch (const SeedError& e) {
        EXPECT_NE(std::string(e.what()).find("reports no USB vendor/product"), std::string::npos);
    }
}

TEST_F(SeedTest, discover_happy_path_fields) {
    scanDevicesFn = []() { return std::vector<Candidate>{cand("Logitech PRO X")}; };
    auto real = discoverRealMouse(v_none(), "PRO X", std::nullopt);
    EXPECT_EQ(real.name, "Logitech PRO X");
    EXPECT_EQ(real.vendor, 0x46d);
    EXPECT_EQ(real.product, 0xc084);
    EXPECT_EQ(real.version, 1);
    EXPECT_EQ(real.node, "/dev/input/event7");
    EXPECT_EQ(real.idsHex(), "0x46d:0xc084");
}

TEST_F(SeedTest, discover_name_override_skips_id_matching) {
    scanDevicesFn = []() {
        return std::vector<Candidate>{cand("My Fancy Mouse", "/dev/input/event9",
                                           std::make_tuple(0x1234, 0x5678, 2))};
    };
    auto real = discoverRealMouse(v_pair(0x46d, 0xc084), "Fallback", std::string("fancy"));
    EXPECT_EQ(real.vendor, 0x1234);
    EXPECT_EQ(real.product, 0x5678);
}

TEST_F(SeedTest, discover_excludes_veloscroll_named_devices) {
    scanDevicesFn = []() { return std::vector<Candidate>{cand("veloscroll-mouse")}; };
    EXPECT_THROW(discoverRealMouse(v_none(), "Fallback", std::nullopt), SeedError);
}

// ---------------- KdePlasmaBackend.seed ----------------

TEST_F(SeedTest, seed_no_file_system_defaults) {
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 5);
    EXPECT_NE(rep.message.find("will use system defaults"), std::string::npos);
    EXPECT_FALSE(rep.target_section.has_value());
    EXPECT_TRUE(rep.changes.empty());
    EXPECT_FALSE(rep.backup_path.has_value());
    EXPECT_TRUE(rep.live_notes.empty());
}

TEST_F(SeedTest, seed_source_group_missing_system_defaults) {
    writeKcminputrc("[KDE]\nSomeKey=1\n");
    std::string before = readKcminputrc();
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 5);
    EXPECT_NE(rep.message.find("will use system defaults"), std::string::npos);
    EXPECT_EQ(readKcminputrc(), before);  // untouched
}

TEST_F(SeedTest, seed_copies_group_excluding_enabled_with_backup) {
    writeKcminputrc(SRC);
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 5);

    EXPECT_EQ(rep.message, "seeded " + TARGET_SEC + " from Libinput][1133][16531][Logitech PRO X");
    std::vector<std::string> keys;
    for (const auto& [k, o, n] : rep.changes) keys.push_back(k);
    EXPECT_TRUE(std::find(keys.begin(), keys.end(), "PointerAcceleration") != keys.end());
    EXPECT_TRUE(std::find(keys.begin(), keys.end(), "ScrollFactor") != keys.end());
    EXPECT_TRUE(std::find(keys.begin(), keys.end(), "Enabled") == keys.end());
    ASSERT_TRUE(rep.backup_path.has_value());
    std::error_code ec;
    EXPECT_TRUE(std::filesystem::exists(rep.backup_path.value(), ec));
    EXPECT_EQ(std::filesystem::path(rep.backup_path.value()).filename().string().rfind("kcminputrc.bak-", 0), 0u);

    IniFile cp = IniParser::parse(readKcminputrc());
    std::map<std::string, std::string> m;
    for (const auto& [k, v] : cp.items(TARGET_SEC)) m[k] = v;
    EXPECT_EQ(m["PointerAcceleration"], "-0.4");
    EXPECT_EQ(m["ScrollFactor"], "1.5");
    EXPECT_TRUE(m.find("Enabled") == m.end());
}

TEST_F(SeedTest, seed_idempotent_second_run_no_changes_no_backup) {
    writeKcminputrc(SRC);
    KdePlasmaBackend backend;
    backend.seed(fakeRealDevice(), "veloscroll-mouse", 5);
    auto baksAfterFirst = listBackups();

    auto rep2 = backend.seed(fakeRealDevice(), "veloscroll-mouse", 5);
    EXPECT_NE(rep2.message.find("already matches"), std::string::npos);
    EXPECT_TRUE(rep2.changes.empty());
    EXPECT_FALSE(rep2.backup_path.has_value());
    EXPECT_EQ(listBackups(), baksAfterFirst);
}

TEST_F(SeedTest, seed_overwrite_removes_stale_target_keys) {
    writeKcminputrc(SRC + "\n[Libinput][1133][16531][veloscroll-mouse]\n"
                          "PointerAcceleration=-0.2\nTapToClick=true\n");
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 5);

    std::map<std::string, std::pair<std::optional<std::string>, std::optional<std::string>>> changes;
    for (const auto& [k, o, n] : rep.changes) changes[k] = {o, n};
    EXPECT_EQ(changes.at("PointerAcceleration").first, std::string("-0.2"));
    EXPECT_EQ(changes.at("PointerAcceleration").second, std::string("-0.4"));
    EXPECT_FALSE(changes.at("ScrollFactor").first.has_value());
    EXPECT_EQ(changes.at("ScrollFactor").second, std::string("1.5"));
    EXPECT_EQ(changes.at("TapToClick").first, std::string("true"));
    EXPECT_FALSE(changes.at("TapToClick").second.has_value());

    IniFile cp = IniParser::parse(readKcminputrc());
    for (const auto& [k, v] : cp.items(TARGET_SEC))
        EXPECT_NE(k, "TapToClick");
}

TEST_F(SeedTest, seed_prunes_old_backups) {
    writeKcminputrc(SRC);
    for (int i = 0; i < 3; ++i) {
        std::ofstream f(kcminputrc() + ".bak-2025010" + std::to_string(i + 1) + "-103000");
        f << "old\n";
    }
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 2);

    EXPECT_EQ(listBackups().size(), 2u);  // the new one + the newest old one survive
    EXPECT_EQ(rep.pruned.size(), 2u);
    for (const auto& n : rep.pruned)
        EXPECT_EQ(n.rfind("kcminputrc.bak-", 0), 0u);
}

TEST_F(SeedTest, seed_prune_zero_is_noop) {
    writeKcminputrc("[s]\nk=v\n");
    {
        std::ofstream f(kcminputrc() + ".bak-20250101-103000");
        f << "old\n";
    }
    EXPECT_TRUE(pruneBackups(kcminputrc(), 0).empty());
    EXPECT_EQ(listBackups(), (std::vector<std::string>{"kcminputrc.bak-20250101-103000"}));
    EXPECT_THROW(pruneBackups(kcminputrc(), -2), SeedError);
}

TEST_F(SeedTest, seed_disabled_backups_writes_nothing) {
    writeKcminputrc(SRC);
    {
        std::ofstream f(kcminputrc() + ".bak-20250101-103000");
        f << "old\n";
    }
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 0);

    EXPECT_FALSE(rep.backup_path.has_value());
    EXPECT_TRUE(rep.pruned.empty());
    EXPECT_EQ(listBackups(), (std::vector<std::string>{"kcminputrc.bak-20250101-103000"}));

    IniFile cp = IniParser::parse(readKcminputrc());
    EXPECT_TRUE(cp.hasSection(TARGET_SEC));  // the seed itself still happened
}

TEST_F(SeedTest, remove_stale_disabled_backups_writes_nothing) {
    writeKcminputrc(SRC + "\n[Libinput][9][9][veloscroll-mouse]\nPointerAcceleration=0.1\n"
                          "\n[" + TARGET_SEC + "]\nPointerAcceleration=-0.4\n");
    {
        std::ofstream f(kcminputrc() + ".bak-20250101-103000");
        f << "old\n";
    }
    auto rep = KdePlasmaBackend().removeStale(fakeRealDevice(), "veloscroll-mouse", 0);

    EXPECT_NE(rep.message.find("removed 1 stale veloscroll-mouse group(s)"), std::string::npos);
    EXPECT_FALSE(rep.backup_path.has_value());
    EXPECT_TRUE(rep.pruned.empty());
    EXPECT_EQ(listBackups(), (std::vector<std::string>{"kcminputrc.bak-20250101-103000"}));
}

TEST_F(SeedTest, seed_live_apply_skip_note_without_dbus) {
    writeKcminputrc(SRC);
    auto rep = KdePlasmaBackend().seed(fakeRealDevice(), "veloscroll-mouse", 5);
    ASSERT_EQ(rep.live_notes.size(), 1u);
    EXPECT_EQ(rep.live_notes[0].rfind("no D-Bus session bus — live apply skipped", 0), 0u);
}

// ---------------- KdePlasmaBackend.applyOnly ----------------

TEST_F(SeedTest, apply_only_no_file) {
    try {
        KdePlasmaBackend().applyOnly(fakeRealDevice(), "veloscroll-mouse");
        FAIL() << "expected SeedError";
    } catch (const SeedError& e) {
        std::string msg = e.what();
        EXPECT_NE(msg.find("nothing to apply"), std::string::npos);
        EXPECT_NE(msg.find("run without --apply-only first"), std::string::npos);
    }
}

TEST_F(SeedTest, apply_only_missing_target_group) {
    writeKcminputrc(SRC);
    try {
        KdePlasmaBackend().applyOnly(fakeRealDevice(), "veloscroll-mouse");
        FAIL() << "expected SeedError";
    } catch (const SeedError& e) {
        EXPECT_NE(std::string(e.what()).find("run without --apply-only first to create it"), std::string::npos);
    }
}

TEST_F(SeedTest, apply_only_success_leaves_file_untouched) {
    std::string content = SRC + "\n[Libinput][1133][16531][veloscroll-mouse]\nPointerAcceleration=-0.9\n";
    writeKcminputrc(content);
    auto rep = KdePlasmaBackend().applyOnly(fakeRealDevice(), "veloscroll-mouse");
    EXPECT_NE(rep.message.find("(no file changes)"), std::string::npos);
    EXPECT_EQ(readKcminputrc(), content);
    ASSERT_EQ(rep.live_notes.size(), 1u);
    EXPECT_EQ(rep.live_notes[0].rfind("no D-Bus session bus", 0), 0u);
}

// ---------------- KdePlasmaBackend.removeStale ----------------

TEST_F(SeedTest, remove_stale_no_file) {
    auto rep = KdePlasmaBackend().removeStale(fakeRealDevice(), "veloscroll-mouse", 5);
    EXPECT_NE(rep.message.find("nothing to remove"), std::string::npos);
}

TEST_F(SeedTest, remove_stale_none_found_touches_nothing) {
    std::string content = SRC + "\n[Libinput][1133][49284][Some Other Mouse]\nPointerAcceleration=0.5\n"
                             + "\n[" + TARGET_SEC + "]\nPointerAcceleration=-0.4\n";
    writeKcminputrc(content);
    std::string before = readKcminputrc();
    auto rep = KdePlasmaBackend().removeStale(fakeRealDevice(), "veloscroll-mouse", 5);
    EXPECT_NE(rep.message.find("no stale veloscroll-mouse groups found"), std::string::npos);
    EXPECT_FALSE(rep.backup_path.has_value());
    EXPECT_EQ(readKcminputrc(), before);
}

TEST_F(SeedTest, remove_stale_deletes_only_old_id_groups) {
    writeKcminputrc(SRC + "\n[Libinput][9][9][veloscroll-mouse]\nPointerAcceleration=0.1\n"
                          "\n[" + TARGET_SEC + "]\nPointerAcceleration=-0.4\n");
    auto rep = KdePlasmaBackend().removeStale(fakeRealDevice(), "veloscroll-mouse", 5);

    EXPECT_NE(rep.message.find("removed 1 stale veloscroll-mouse group(s)"), std::string::npos);
    EXPECT_NE(rep.message.find("[Libinput][9][9][veloscroll-mouse]"), std::string::npos);
    ASSERT_TRUE(rep.backup_path.has_value());
    std::error_code ec;
    EXPECT_TRUE(std::filesystem::exists(rep.backup_path.value(), ec));

    IniFile cp = IniParser::parse(readKcminputrc());
    EXPECT_FALSE(cp.hasSection("Libinput][9][9][veloscroll-mouse"));
    EXPECT_TRUE(cp.hasSection(TARGET_SEC));
    EXPECT_TRUE(cp.hasSection("Libinput][1133][16531][Logitech PRO X"));
}

// ---------------- liveApply (D-Bus faked at the subprocess level) ----------------

TEST_F(SeedTest, live_apply_full_property_sequence) {
    dbusHarness();
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", FULL_OPTIONS);

    EXPECT_EQ(dbusSets, (std::vector<std::tuple<std::string, std::string, std::string>>{
        {"pointerAcceleration", "d", "-0.4"},
        {"pointerAccelerationProfileAdaptive", "b", "true"},
        {"pointerAccelerationProfileFlat", "b", "false"},
        {"scrollFactor", "d", "1.5"},
        {"middleEmulation", "b", "true"},
        {"naturalScroll", "b", "false"},
        {"leftHanded", "b", "true"},
        {"scrollEdge", "b", "false"},
        {"scrollTwoFinger", "b", "false"},
        {"scrollOnButtonDown", "b", "true"},
        {"scrollButton", "u", "276"},
    }));
    ASSERT_EQ(notes.size(), 1u);
    EXPECT_EQ(notes[0].rfind("applied live via KWin: ", 0), 0u);
    EXPECT_NE(notes[0].find("pointerAcceleration=-0.4"), std::string::npos);
    EXPECT_NE(notes[0].find("scrollOnButtonDown=true"), std::string::npos);
}

TEST_F(SeedTest, live_apply_profile_one_sets_flat) {
    dbusHarness();
    KdePlasmaBackend().liveApply("veloscroll-mouse", {{"PointerAccelerationProfile", "1"}});
    EXPECT_EQ(dbusSets, (std::vector<std::tuple<std::string, std::string, std::string>>{
        {"pointerAccelerationProfileFlat", "b", "true"},
        {"pointerAccelerationProfileAdaptive", "b", "false"},
    }));
}

TEST_F(SeedTest, live_apply_unknown_scroll_method_is_file_only) {
    dbusHarness();
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", {{"ScrollMethod", "7"}});
    EXPECT_TRUE(dbusSets.empty());
    EXPECT_TRUE(notes.empty());
}

TEST_F(SeedTest, live_apply_failed_set_reported_but_value_saved) {
    dbusHarness("veloscroll-mouse", std::nullopt, std::string("pointerAcceleration"));
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", FULL_OPTIONS);

    bool found = false;
    for (const auto& [p, t, v] : dbusSets)
        if (p == "pointerAcceleration" && t == "d" && v == "-0.4") found = true;
    EXPECT_TRUE(found);  // the call was still made

    std::vector<std::string> failed;
    for (const auto& n : notes)
        if (n.rfind("LIVE APPLY FAILED", 0) == 0) failed.push_back(n);
    ASSERT_EQ(failed.size(), 1u);
    EXPECT_EQ(failed[0], "LIVE APPLY FAILED — pointerAcceleration: Access denied (the value is still saved to kcminputrc)");

    std::vector<std::string> applied;
    for (const auto& n : notes)
        if (n.rfind("applied live via KWin", 0) == 0) applied.push_back(n);
    ASSERT_EQ(applied.size(), 1u);
    EXPECT_EQ(applied[0].find("pointerAcceleration="), std::string::npos);
}

TEST_F(SeedTest, live_apply_no_dbus_env) {
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", FULL_OPTIONS);
    EXPECT_EQ(notes, (std::vector<std::string>{"no D-Bus session bus — live apply skipped; the settings take effect when the device next registers (or after re-login)"}));
}

TEST_F(SeedTest, live_apply_busctl_missing) {
    ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/fake/bus", 1);
    whichFn = [](const std::string&) -> std::string { return ""; };
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", FULL_OPTIONS);
    EXPECT_EQ(notes, (std::vector<std::string>{"busctl not found — live apply skipped; the settings are in kcminputrc only"}));
}

TEST_F(SeedTest, live_apply_device_not_registered) {
    ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/fake/bus", 1);
    whichFn = [](const std::string& name) -> std::string {
        return name == "busctl" ? "/usr/bin/busctl" : "";
    };
    virtualNodeFn = [](const std::string&) -> std::optional<std::string> { return std::nullopt; };
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", FULL_OPTIONS);
    EXPECT_EQ(notes, (std::vector<std::string>{"veloscroll-mouse not registered with KWin (is veloscroll running?) — live apply skipped; re-run after starting it"}));
}

TEST_F(SeedTest, live_apply_name_mismatch) {
    dbusHarness("veloscroll-mouse", std::string("some-other-device"));
    auto notes = KdePlasmaBackend().liveApply("veloscroll-mouse", FULL_OPTIONS);
    EXPECT_EQ(notes, (std::vector<std::string>{"veloscroll-mouse not found among KWin's input devices — live apply skipped; the settings are in kcminputrc only"}));
}

// ---------------- run() (in-process CLI) ----------------

TEST_F(SeedTest, main_refuses_root) {
    geteuidFn = []() { return 0; };
    vstest::StderrCapture cap;
    int rc = run({});
    EXPECT_EQ(rc, 1);
    EXPECT_NE(cap.get().find("refusing to run as root"), std::string::npos);
}

TEST_F(SeedTest, main_unsupported_de_wm) {
    discoverFn = [](const Value&, const std::string&, const std::optional<std::string>&) {
        return fakeRealDevice();
    };
    g.DE_WM = "gnome";
    vstest::StderrCapture cap;
    int rc = run({});
    std::string err = cap.get();
    EXPECT_EQ(rc, 1);
    EXPECT_NE(err.find("unsupported DE_WM 'gnome'"), std::string::npos);
    EXPECT_NE(err.find("'kde-plasma'"), std::string::npos);
}

TEST_F(SeedTest, main_seed_run_prints_report) {
    writeKcminputrc(SRC);
    discoverFn = [](const Value&, const std::string&, const std::optional<std::string>&) {
        return fakeRealDevice();
    };
    vstest::StdoutCapture out;
    int rc = run({});
    std::string o = out.get();
    EXPECT_EQ(rc, 0);
    EXPECT_NE(o.find("real mouse : Logitech PRO X (0x46d:0x4093) at /dev/input/event7"), std::string::npos);
    EXPECT_NE(o.find(TARGET_SEC + ":"), std::string::npos);
    EXPECT_NE(o.find("PointerAcceleration: (none) -> -0.4"), std::string::npos);
    EXPECT_NE(o.find("backup     : "), std::string::npos);
    EXPECT_NE(o.find("live       : no D-Bus session bus — live apply skipped"), std::string::npos);
}

TEST_F(SeedTest, main_name_override_no_kcminputrc) {
    scanDevicesFn = []() {
        return std::vector<Candidate>{cand("My Fancy Mouse", "/dev/input/event7",
                                           std::make_tuple(0x1234, 0x5678, 2))};
    };
    vstest::StdoutCapture out;
    int rc = run({"--name", "fancy"});
    std::string o = out.get();
    EXPECT_EQ(rc, 0);
    EXPECT_NE(o.find("real mouse : My Fancy Mouse (0x1234:0x5678) at /dev/input/event7"), std::string::npos);
    EXPECT_NE(o.find("no per-device settings for My Fancy Mouse in kcminputrc — veloscroll-mouse will use system defaults"), std::string::npos);
}

TEST_F(SeedTest, main_discovery_failure_exits_one) {
    scanDevicesFn = []() { return std::vector<Candidate>{}; };
    vstest::StderrCapture cap;
    int rc = run({});
    EXPECT_EQ(rc, 1);
    EXPECT_NE(cap.get().find("no matching real mouse found"), std::string::npos);
}
