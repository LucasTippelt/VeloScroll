// Unit tier: ListDeviceNames and ListButtonPresses (the device factories are patched via the
// global g, the C++ seam for the Python module-level evdev patching). Port of
// tests/test_list_scripts.py.

#include <thread>
#include <vector>

#include "listbtn/listbtn.h"
#include "listdev/listdev.h"
#include "testutil.h"

namespace vs = veloscroll;

// A device with a fixed name + USB ids and no event stream (enough for ListDeviceNames, which
// only reads name() and info()).
class StaticDev : public vs::IInputDevice {
public:
    StaticDev(std::string path, std::string name, int vendor, int product)
        : path_(std::move(path)), name_(std::move(name)) {
        info_.vendor = vendor;
        info_.product = product;
        info_.version = 1;
    }
    void grab() override {}
    void ungrab() override {}
    void close() override {}
    int fileno() const override { return -1; }
    std::optional<vs::InputEvent> readOne() override { return std::nullopt; }
    std::string name() const override { return name_; }
    std::string path() const override { return path_; }
    vs::DeviceInfo info() const override { return info_; }
    vs::CapSet capabilities() const override { return {}; }

private:
    std::string path_, name_;
    vs::DeviceInfo info_;
};

class ListScriptsTest : public ::testing::Test {
protected:
    void SetUp() override { vs::resetDaemon(); }
    void TearDown() override { vs::resetDaemon(); }
};

// ---------------- ListDeviceNames ----------------

TEST_F(ListScriptsTest, listDeviceNamesPrintsPathNameAndIds) {
    auto d1 = std::make_shared<StaticDev>("/dev/input/event1", "Logitech PRO X", 0x46d, 0xc084);
    auto d2 = std::make_shared<StaticDev>("/dev/input/event2", "Keyboard", 0x46d, 0xc07d);
    vs::g.list_devices_factory = []() {
        return std::vector<std::string>{"/dev/input/event1", "/dev/input/event2"};
    };
    vs::g.device_factory = [d1, d2](const std::string& path) -> std::shared_ptr<vs::IInputDevice> {
        return path == "/dev/input/event1" ? d1 : d2;
    };

    vstest::StdoutCapture cap;
    int rc = vs::runListDeviceNames();
    std::string out = cap.get();
    EXPECT_EQ(rc, 0);
    EXPECT_NE(out.find("/dev/input/event1 -> Logitech PRO X 0x46d 0xc084"), std::string::npos);
    EXPECT_NE(out.find("/dev/input/event2 -> Keyboard 0x46d 0xc07d"), std::string::npos);
}

TEST_F(ListScriptsTest, listDeviceNamesSkipsUnopenableWithStderrNote) {
    auto d1 = std::make_shared<StaticDev>("/dev/input/event1", "Test Mouse", 0x46d, 0xc084);
    vs::g.list_devices_factory = []() {
        return std::vector<std::string>{"/dev/input/event1", "/dev/input/event2"};
    };
    vs::g.device_factory = [d1](const std::string& path) -> std::shared_ptr<vs::IInputDevice> {
        if (path == "/dev/input/event1") return d1;
        throw vs::EvdevError("device busy", 0);
    };

    vstest::StdoutCapture cap;
    vstest::StderrCapture err;
    int rc = vs::runListDeviceNames();
    std::string out = cap.get();
    std::string e = err.get();
    EXPECT_EQ(rc, 0);
    EXPECT_NE(out.find("/dev/input/event1 -> Test Mouse 0x46d 0xc084"), std::string::npos);
    EXPECT_EQ(out.find("event2"), std::string::npos);
    EXPECT_NE(e.find("skipping /dev/input/event2: device busy"), std::string::npos);
}

TEST_F(ListScriptsTest, listDeviceNamesNoneReadableExitsOne) {
    vs::g.list_devices_factory = []() { return std::vector<std::string>{}; };
    vstest::StderrCapture err;
    int rc = vs::runListDeviceNames();
    EXPECT_EQ(rc, 1);
    EXPECT_NE(err.get().find("no readable input devices"), std::string::npos);
}

// ---------------- ListButtonPresses ----------------

namespace {
// Run runListButtonPresses in a thread, wait until `needle` appears in the captured stdout, then
// stop it and return (rc, full stdout). The read loop blocks on poll() in production, so the
// finite fake queue is drained in the first cycle and the loop is released via the stop event.
struct BtnResult {
    int rc;
    std::string out;
};
BtnResult runBtn(const std::string& arg, const std::string& needle) {
    vs::StopEvent stop;
    vstest::StdoutCapture cap;
    int rc = -1;
    std::thread t([&] { rc = vs::runListButtonPresses(arg, &stop); });
    std::string full;
    vstest::waitUntil([&] {
        full += cap.get();
        return full.find(needle) != std::string::npos;
    });
    stop.set();
    t.join();
    full += cap.get();
    return {rc, full};
}
}  // namespace

TEST_F(ListScriptsTest, buttonPressesNumberArgMapsToEventPath) {
    std::string opened;
    auto fake = std::make_shared<vsfakes::FakeDev>("/dev/input/event30", "Test Mouse");
    fake->push(vs::ecode::EV_KEY, 275, 1);  // BTN_SIDE press -> printed
    fake->push(vs::ecode::EV_REL, vs::ecode::REL_Y, 4);  // movement -> filtered out (not EV_KEY)
    fake->push(vs::ecode::EV_KEY, 276, 0);  // BTN_EXTRA release -> printed
    vs::g.device_factory = [fake, &opened](const std::string& path) -> std::shared_ptr<vs::IInputDevice> {
        opened = path;
        return fake;
    };

    auto r = runBtn("30", "276 0");
    EXPECT_EQ(r.rc, 0);
    EXPECT_EQ(opened, "/dev/input/event30");
    EXPECT_NE(r.out.find("press the candidate side buttons; Ctrl-C to stop"), std::string::npos);
    std::vector<std::string> lines;
    std::istringstream iss(r.out);
    std::string line;
    while (std::getline(iss, line))
        if (!line.empty()) lines.push_back(line);
    ASSERT_GE(lines.size(), 2u);
    EXPECT_EQ(lines[lines.size() - 2], "275 1");
    EXPECT_EQ(lines[lines.size() - 1], "276 0");
}

TEST_F(ListScriptsTest, buttonPressesFullPathPassthrough) {
    std::string opened;
    auto fake = std::make_shared<vsfakes::FakeDev>("/dev/input/by-id/usb-test-mouse-event-mouse", "Test Mouse");
    vs::g.device_factory = [fake, &opened](const std::string& path) -> std::shared_ptr<vs::IInputDevice> {
        opened = path;
        return fake;
    };

    vs::StopEvent stop;
    vstest::StdoutCapture cap;
    int rc = -1;
    std::thread t([&] { rc = vs::runListButtonPresses("/dev/input/by-id/usb-test-mouse-event-mouse", &stop); });
    vstest::waitUntil([&] {
        cap.get();
        return opened == "/dev/input/by-id/usb-test-mouse-event-mouse";
    });
    stop.set();
    t.join();
    EXPECT_EQ(rc, 0);
    EXPECT_EQ(opened, "/dev/input/by-id/usb-test-mouse-event-mouse");
}

TEST_F(ListScriptsTest, buttonPressesInvalidArgExitsOne) {
    bool opened = false;
    vs::g.device_factory = [&opened](const std::string&) -> std::shared_ptr<vs::IInputDevice> {
        opened = true;
        return nullptr;
    };
    vstest::StderrCapture err;
    int rc = vs::runListButtonPresses("abc", nullptr);
    EXPECT_EQ(rc, 1);
    EXPECT_FALSE(opened);
    EXPECT_NE(err.get().find("'abc' is neither an event number nor a device path"), std::string::npos);
}

TEST_F(ListScriptsTest, buttonPressesPermissionErrorMessage) {
    vs::g.device_factory = [](const std::string&) -> std::shared_ptr<vs::IInputDevice> {
        throw vs::EvdevError("Permission denied", EACCES);
    };
    vstest::StderrCapture err;
    int rc = vs::runListButtonPresses("42", nullptr);
    EXPECT_EQ(rc, 1);
    EXPECT_NE(err.get().find("/dev/input/event42: no permission: run as root or add user to input group"),
              std::string::npos);
}

TEST_F(ListScriptsTest, buttonPressesEndOfStreamIsCleanExit) {
    auto fake = std::make_shared<vsfakes::FakeDev>("/dev/input/event30", "Test Mouse");
    fake->push(vs::ecode::EV_KEY, 275, 1);  // event before the "interrupt" still printed
    vs::g.device_factory = [fake](const std::string&) -> std::shared_ptr<vs::IInputDevice> { return fake; };

    auto r = runBtn("30", "275 1");
    EXPECT_EQ(r.rc, 0);
    EXPECT_NE(r.out.find("275 1"), std::string::npos);
}
