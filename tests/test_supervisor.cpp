// Integration tier: supervisor() — periodic scan, run-thread start/release/reap, and failed-scan
// safety — port of test_supervisor.py.
#include "testutil.h"

#include <atomic>

using namespace veloscroll;
using vstest::DaemonTest;

namespace {

// The supervisor-only harness: a fake bus + a controllable list_devices + a start() that launches
// one supervisor thread. The iteration interval is shrunk to 50ms for fast iterations.
class SupHarness {
public:
    SupHarness() {
        veloscroll::resetDaemon();
        g.supervisor_interval = 0.05;
        static int counter = 0;
        g.CONFIG_PATH = "/tmp/veloscroll-sup-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
        bus_ = std::make_shared<vsfakes::FakeBus>();
        matches_ = std::make_shared<std::vector<std::string>>();
        throw_flag_ = std::make_shared<std::atomic<bool>>(false);
        auto bus = bus_;
        auto matches = matches_;
        auto throw_flag = throw_flag_;
        auto mu = &matches_mu_;
        g.device_factory = [bus](const std::string& path) -> std::shared_ptr<IInputDevice> {
            auto dev = std::make_shared<vsfakes::FakeDev>(path);
            {
                std::lock_guard<std::mutex> lk(bus->mu);
                bus->created.push_back(dev);
            }
            return dev;
        };
        g.uinput_factory = [bus](const CapSet&, const std::string& name, int, int, int) -> std::shared_ptr<IUInput> {
            auto ui = std::make_shared<vsfakes::FakeUI>(name);
            bus->ui = ui;
            return ui;
        };
        g.list_devices_factory = [throw_flag, matches, mu]() -> std::vector<std::string> {
            if (*throw_flag) throw std::runtime_error("boom");
            std::lock_guard<std::mutex> lk(*mu);
            return *matches;
        };
    }
    ~SupHarness() {
        g.stop.set();
        if (sup_t_) sup_t_->join();
        std::vector<std::shared_ptr<ManagedThread>> threads;
        {
            std::lock_guard<std::mutex> lk(g.lock);
            for (auto& kv : g.active) threads.push_back(kv.second);
            for (auto& kv : g.read_stop) kv.second->set();
        }
        for (auto& t : threads) t->join();
        veloscroll::resetDaemon();
    }
    void start() { sup_t_ = std::make_shared<ManagedThread>([]() { veloscroll::supervisor(); }); }
    void setMatches(const std::vector<std::string>& m) {
        std::lock_guard<std::mutex> lk(matches_mu_);
        *matches_ = m;
    }
    void makeScanFail() { *throw_flag_ = true; }
    vsfakes::FakeBus* bus() { return bus_.get(); }

private:
    std::shared_ptr<vsfakes::FakeBus> bus_;
    std::shared_ptr<std::vector<std::string>> matches_;
    std::shared_ptr<std::atomic<bool>> throw_flag_;
    std::mutex matches_mu_;
    std::shared_ptr<ManagedThread> sup_t_;
};

// The run() device is the created FakeDev that has not been closed (the find_matches probes are).
vsfakes::FakeDev* runDev(vsfakes::FakeBus* bus) {
    std::lock_guard<std::mutex> lk(bus->mu);
    for (auto& dev : bus->created)
        if (dev->closeCount() == 0) return dev.get();
    return nullptr;
}

}  // namespace

TEST_F(DaemonTest, failed_scan_is_logged_and_changes_nothing) {
    SupHarness sup;
    sup.setMatches({"/dev/input/fakeA"});
    vstest::StdoutCapture cap;
    sup.start();
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.active.count("/dev/input/fakeA") && g.active["/dev/input/fakeA"]->isAlive();
    });
    vsfakes::FakeDev* run_dev = runDev(sup.bus());
    ASSERT_NE(run_dev, nullptr);

    sup.makeScanFail();  // scan now fails every iteration
    vstest::waitUntil([&]() { return cap.get().find("scan failed: boom") != std::string::npos; });

    std::this_thread::sleep_for(std::chrono::milliseconds(150));  // several more failed iterations
    {
        std::lock_guard<std::mutex> lk(g.lock);
        EXPECT_TRUE(g.active.count("/dev/input/fakeA") && g.active["/dev/input/fakeA"]->isAlive());
    }
    EXPECT_EQ(run_dev->closeCount(), 0);  // a failed scan must never release or restart threads
}

TEST_F(DaemonTest, device_started_then_released_when_deselected) {
    SupHarness sup;
    sup.setMatches({"/dev/input/fakeA"});
    vstest::StdoutCapture cap;
    sup.start();
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.active.count("/dev/input/fakeA") && g.active["/dev/input/fakeA"]->isAlive();
    });
    std::shared_ptr<ManagedThread> t;
    {
        std::lock_guard<std::mutex> lk(g.lock);
        t = g.active["/dev/input/fakeA"];
    }
    EXPECT_NE(cap.get().find("grabbed /dev/input/fakeA Fallback Sim Mouse"), std::string::npos);

    sup.setMatches({});  // config no longer selects this mouse -> release it next iteration
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return !g.active.count("/dev/input/fakeA");
    }, 5.0);
    EXPECT_FALSE(t->isAlive());
}

TEST_F(DaemonTest, dead_thread_is_restarted_while_still_selected) {
    SupHarness sup;
    sup.setMatches({"/dev/input/fakeA"});
    sup.start();
    vstest::waitUntil([]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.active.count("/dev/input/fakeA") && g.active["/dev/input/fakeA"]->isAlive();
    });
    std::shared_ptr<ManagedThread> t;
    {
        std::lock_guard<std::mutex> lk(g.lock);
        t = g.active["/dev/input/fakeA"];
    }

    vsfakes::FakeDev* run_dev = runDev(sup.bus());
    ASSERT_NE(run_dev, nullptr);
    run_dev->close();  // simulate the device node vanishing mid-session
    vstest::waitUntil([&]() {
        std::lock_guard<std::mutex> lk(g.lock);
        return g.active.count("/dev/input/fakeA") && g.active["/dev/input/fakeA"] != t
               && g.active["/dev/input/fakeA"]->isAlive();
    }, 5.0);  // reaped, then a fresh run() thread started for the same path
}

TEST_F(DaemonTest, empty_first_scan_reports_waiting) {
    SupHarness sup;
    sup.setMatches({});  // no matching device at all
    vstest::StdoutCapture cap;
    sup.start();
    vstest::waitUntil([&]() { return cap.get().find("no matching device yet — waiting") != std::string::npos; }, 3.0);
}
