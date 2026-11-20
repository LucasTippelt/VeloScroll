#ifndef VELOSCROLL_TEST_UTIL_H
#define VELOSCROLL_TEST_UTIL_H

// Shared gtest helpers for the VeloScroll suite — the C++ port of tests/conftest.py.
//
// The Python suite re-imports the veloscroll module per scenario (importlib.reload) and
// snapshots/restores its globals. C++ has a single global `g`, so resetDaemon() gives every
// test a clean slate, and ReloadedConfig()/SimHarness() bring it up in a scenario config's
// state (the C++ equivalent of reload_vs / sim).

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "daemon/daemon.h"
#include "fakes.h"
#include "gtest/gtest.h"

namespace vstest {

// Poll cond() until truthy; throw after `timeout` seconds.
template <typename F>
inline void waitUntil(F cond, double timeout = 5.0) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeout);
    while (!cond()) {
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("condition not met within timeout");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Captures stdout (the daemon logs to stdout). get() returns everything captured so far
// (non-clearing, so a waitUntil loop keeps seeing a line once it has been printed).
class StdoutCapture {
public:
    StdoutCapture() {
        saved_fd_ = ::dup(STDOUT_FILENO);
        static int counter = 0;
        tmp_path_ = "/tmp/veloscroll-capture-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
        out_file_ = std::fopen(tmp_path_.c_str(), "w");
        ::dup2(::fileno(out_file_), STDOUT_FILENO);
    }
    ~StdoutCapture() {
        std::fflush(stdout);
        if (saved_fd_ >= 0) ::dup2(saved_fd_, STDOUT_FILENO);
        if (saved_fd_ >= 0) ::close(saved_fd_);
        if (out_file_) std::fclose(out_file_);
        out_ = readAll();
        ::remove(tmp_path_.c_str());
    }
    // Returns the output since the last get() call (clearing, like capsys.readouterr()).
    std::string get() {
        std::fflush(stdout);
        std::string all = readAll();
        std::string out = all.substr(offset_);
        offset_ = all.size();
        return out;
    }

private:
    std::string readAll() {
        std::ifstream f(tmp_path_);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
    int saved_fd_ = -1;
    std::string tmp_path_;
    std::FILE* out_file_ = nullptr;
    std::string out_;
    size_t offset_ = 0;
};

// Captures stderr (the CLI helpers report errors to stderr). Mirrors StdoutCapture.
class StderrCapture {
public:
    StderrCapture() {
        saved_fd_ = ::dup(STDERR_FILENO);
        static int counter = 0;
        tmp_path_ = "/tmp/veloscroll-err-capture-" + std::to_string(::getpid()) + "-" +
                    std::to_string(counter++);
        err_file_ = std::fopen(tmp_path_.c_str(), "w");
        ::dup2(::fileno(err_file_), STDERR_FILENO);
    }
    ~StderrCapture() {
        std::fflush(stderr);
        if (saved_fd_ >= 0) ::dup2(saved_fd_, STDERR_FILENO);
        if (saved_fd_ >= 0) ::close(saved_fd_);
        if (err_file_) std::fclose(err_file_);
        err_ = readAll();
        ::remove(tmp_path_.c_str());
    }
    std::string get() {
        std::fflush(stderr);
        return readAll();
    }

private:
    std::string readAll() {
        std::ifstream f(tmp_path_);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
    int saved_fd_ = -1;
    std::string tmp_path_;
    std::FILE* err_file_ = nullptr;
    std::string err_;
};

// Base fixture: a clean daemon slate before and after every test.
class DaemonTest : public ::testing::Test {
protected:
    void SetUp() override { veloscroll::resetDaemon(); }
    void TearDown() override {
        veloscroll::g.stop.set();  // stop any loop threads a test started
        veloscroll::resetDaemon();
    }
};

// Bring the daemon up in a scenario config's state (the C++ reload_vs). Writes the ini to a
// temp file, points CONFIG_PATH at it, and runs startup() (capturing the startup stdout).
class ReloadedConfig {
public:
    explicit ReloadedConfig(const std::string& iniText, const std::string& name = "config.ini") {
        veloscroll::resetDaemon();
        static int counter = 0;
        path_ = "/tmp/veloscroll-" + name + "-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
        if (!iniText.empty()) {
            std::ofstream f(path_);
            f << iniText;
            f.close();
        }
        veloscroll::g.CONFIG_PATH = path_;
        StdoutCapture cap;
        veloscroll::startup();
        startup_out_ = cap.get();
    }
    ~ReloadedConfig() {
        veloscroll::g.stop.set();
        ::remove(path_.c_str());
        veloscroll::resetDaemon();
    }
    const std::string& startupOut() const { return startup_out_; }

private:
    std::string path_;
    std::string startup_out_;
};

// The full in-process daemon harness (the C++ sim): a scenario config, fake device + UInput
// recorder, and ticker()/run("sim://mouse") running as threads. On destruction the device is
// closed (run() exits) and the loop threads are stopped and joined.
class SimHarness {
public:
    explicit SimHarness(const std::string& iniText = "") {
        veloscroll::resetDaemon();
        static int counter = 0;
        cfg_path_ = "/tmp/veloscroll-sim-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
        if (!iniText.empty()) {
            std::ofstream f(cfg_path_);
            f << iniText;
            f.close();
        }
        veloscroll::g.CONFIG_PATH = cfg_path_;
        {
            StdoutCapture cap;  // tight scope: restore stdout before the loop threads start, so their
            veloscroll::startup();  // log lines (e.g. the grab line) reach an outer capture
            startup_out_ = cap.get();
        }

        bus_ = std::make_shared<vsfakes::FakeBus>();
        auto bus = bus_;
        veloscroll::g.device_factory = [bus](const std::string& path) -> std::shared_ptr<veloscroll::IInputDevice> {
            auto dev = std::make_shared<vsfakes::FakeDev>(path);
            {
                std::lock_guard<std::mutex> lk(bus->mu);
                bus->created.push_back(dev);
            }
            return dev;
        };
        veloscroll::g.uinput_factory = [bus](const veloscroll::CapSet&, const std::string& name, int, int, int)
                                          -> std::shared_ptr<veloscroll::IUInput> {
            auto ui = std::make_shared<vsfakes::FakeUI>(name);
            bus->ui = ui;
            return ui;
        };
        veloscroll::g.list_devices_factory = []() { return std::vector<std::string>{"sim://mouse"}; };
        veloscroll::g.state_writing = true;

        ticker_t_ = std::make_shared<veloscroll::ManagedThread>([]() { veloscroll::ticker(); });
        run_t_ = std::make_shared<veloscroll::ManagedThread>([]() { veloscroll::run("sim://mouse"); });
        waitUntil([bus]() { return bus->ui != nullptr; });
    }
    ~SimHarness() {
        std::vector<std::shared_ptr<vsfakes::FakeDev>> devs;
        {
            std::lock_guard<std::mutex> lk(bus_->mu);
            devs = bus_->created;
        }
        for (auto& dev : devs) dev->close();  // every reader ends -> run thread exits
        veloscroll::g.stop.set();
        if (run_t_) run_t_->join();
        if (ticker_t_) ticker_t_->join();
        ::remove(cfg_path_.c_str());
        veloscroll::resetDaemon();
    }
    vsfakes::FakeBus* bus() { return bus_.get(); }
    vsfakes::FakeDev* dev() {
        std::lock_guard<std::mutex> lk(bus_->mu);
        return bus_->created.empty() ? nullptr : bus_->created[0].get();
    }
    vsfakes::FakeUI* ui() { return bus_->ui.get(); }
    const std::string& startupOut() const { return startup_out_; }

private:
    std::string cfg_path_;
    std::string startup_out_;
    std::shared_ptr<vsfakes::FakeBus> bus_;
    std::shared_ptr<veloscroll::ManagedThread> ticker_t_, run_t_;
};

} // namespace vstest

#endif // VELOSCROLL_TEST_UTIL_H
