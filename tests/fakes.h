#ifndef VELOSCROLL_TEST_FAKES_H
#define VELOSCROLL_TEST_FAKES_H

// In-process fakes for the daemon integration tests — the C++ port of tests/fakes.py.
//
// FakeDev is a queue-backed stand-in for a real /dev/input node. A wake-up pipe makes
// poll(fileno()) ready when an event is pushed or the device is closed (closing the pipe
// makes poll report EBADF, like a real vanished node). FakeUI records every write/syn/close
// instead of touching /dev/uinput. Every open_device() hands out a *fresh* FakeDev, mirroring
// real evdev (open = new fd; find_matches opens+closes each candidate per scan).

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

#include "evdev.h"

namespace vsfakes {

// One recorded UInput write: (type, code, value) or a full event.
struct UiWrite {
    int type = 0;
    int code = 0;
    int value = 0;
    bool is_event = false;  // true when written via writeEvent (carries the kernel ts)
    bool operator==(const UiWrite& o) const {
        return type == o.type && code == o.code && value == o.value && is_event == o.is_event;
    }
};

class FakeUI : public veloscroll::IUInput {
public:
    explicit FakeUI(std::string name = "") : name_(std::move(name)) {}
    void write(int type, int code, int value) override {
        std::lock_guard<std::mutex> lk(m_);
        writes_.push_back(UiWrite{type, code, value, false});
    }
    void writeEvent(const veloscroll::InputEvent& ev) override {
        std::lock_guard<std::mutex> lk(m_);
        writes_.push_back(UiWrite{ev.type, ev.code, ev.value, true});
    }
    void syn() override {
        std::lock_guard<std::mutex> lk(m_);
        syn_count_++;
    }
    void close() override {
        std::lock_guard<std::mutex> lk(m_);
        close_count_++;
    }
    std::vector<UiWrite> writes() const {
        std::lock_guard<std::mutex> lk(m_);
        return writes_;
    }
    int synCount() const {
        std::lock_guard<std::mutex> lk(m_);
        return syn_count_;
    }
    int closeCount() const {
        std::lock_guard<std::mutex> lk(m_);
        return close_count_;
    }
    const std::string& name() const { return name_; }

private:
    mutable std::mutex m_;
    std::vector<UiWrite> writes_;
    int syn_count_ = 0;
    int close_count_ = 0;
    std::string name_;
};

class FakeDev : public veloscroll::IInputDevice {
public:
    explicit FakeDev(std::string path = "sim://mouse", std::string name = "Fallback Sim Mouse")
        : path_(std::move(path)), name_(std::move(name)) {
        info_.vendor = 0x1234;
        info_.product = 0x5678;
        info_.version = 1;
        if (::pipe(pipefd_) == 0) {
            ::fcntl(pipefd_[0], F_SETFL, O_NONBLOCK);
            ::fcntl(pipefd_[1], F_SETFL, O_NONBLOCK);
        }
    }
    ~FakeDev() override { close(); }

    void grab() override { grab_count_++; }
    void ungrab() override {}
    void close() override {
        std::lock_guard<std::mutex> lk(m_);
        if (closed_) return;  // idempotent
        closed_ = true;
        close_count_++;
        int r = pipefd_[0], w = pipefd_[1];
        pipefd_[0] = pipefd_[1] = -1;
        if (r >= 0) ::close(r);
        if (w >= 0) ::close(w);
    }
    int fileno() const override {
        std::lock_guard<std::mutex> lk(m_);
        return closed_ ? -1 : pipefd_[0];
    }
    std::optional<veloscroll::InputEvent> readOne() override {
        std::lock_guard<std::mutex> lk(m_);
        if (pipefd_[0] >= 0) {
            char buf[256];
            ::read(pipefd_[0], buf, sizeof(buf));  // drain the wake-up byte (non-blocking)
        }
        if (q_.empty()) return std::nullopt;
        veloscroll::InputEvent ev = q_.front();
        q_.pop_front();
        return ev;
    }
    std::string name() const override { return name_; }
    std::string path() const override { return path_; }
    veloscroll::DeviceInfo info() const override { return info_; }
    veloscroll::CapSet capabilities() const override {
        return {{veloscroll::ecode::EV_REL, {veloscroll::ecode::REL_X, veloscroll::ecode::REL_Y}},
                {veloscroll::ecode::EV_KEY, {veloscroll::ecode::BTN_SIDE, veloscroll::ecode::BTN_EXTRA}}};
    }

    // Enqueue one scripted event with a wall-clock kernel timestamp (and wake any poll()).
    void push(int type, int code, int value) {
        veloscroll::InputEvent ev;
        ev.type = type;
        ev.code = code;
        ev.value = value;
        auto now = std::chrono::system_clock::now().time_since_epoch();
        ev.sec = (int)std::chrono::duration_cast<std::chrono::seconds>(now).count();
        ev.usec = (int)(std::chrono::duration_cast<std::chrono::microseconds>(now).count() % 1000000);
        {
            std::lock_guard<std::mutex> lk(m_);
            q_.push_back(ev);
        }
        if (pipefd_[1] >= 0) {
            char c = 0;
            ::write(pipefd_[1], &c, 1);  // non-blocking; a full buffer (reader gone) is harmless
        }
    }

    int grabCount() const { return grab_count_; }
    int closeCount() const {
        std::lock_guard<std::mutex> lk(m_);
        return close_count_;
    }

private:
    mutable std::mutex m_;
    std::string path_, name_;
    veloscroll::DeviceInfo info_;
    std::deque<veloscroll::InputEvent> q_;
    int pipefd_[2] = {-1, -1};
    bool closed_ = false;
    int close_count_ = 0;
    int grab_count_ = 0;
};

// What installFakes returns: every FakeDev handed out (in order) + the UInput holder.
// `created` is appended from the supervisor/run threads and read from the test thread, so it is
// guarded by `mu`.
struct FakeBus {
    std::mutex mu;
    std::vector<std::shared_ptr<FakeDev>> created;
    std::shared_ptr<FakeUI> ui;  // set once run() creates the virtual mouse
};

} // namespace vsfakes

#endif // VELOSCROLL_TEST_FAKES_H
