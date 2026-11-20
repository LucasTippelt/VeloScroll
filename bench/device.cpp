#include "bench/bench.h"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>

namespace vsbench {

// ---------------- BenchMouse ----------------

BenchMouse::BenchMouse() {
    veloscroll::CapSet caps;
    caps[veloscroll::ecode::EV_REL] = {veloscroll::ecode::REL_X, veloscroll::ecode::REL_Y};
    caps[veloscroll::ecode::EV_KEY] = {veloscroll::ecode::BTN_SIDE, veloscroll::ecode::BTN_EXTRA,
                                       veloscroll::ecode::BTN_LEFT};
    try {
        ui_ = veloscroll::createRealUInput(caps, "bench-mouse", 0x46d, 0xc084, 1);
        ok_ = true;
    } catch (const std::exception& exc) {
        error_ = exc.what();
    }
}

BenchMouse::~BenchMouse() {
    if (ui_) {
        try { ui_->close(); } catch (const std::exception&) {}
    }
}

void BenchMouse::emitKey(int code, int value) {
    if (ui_) {
        ui_->write(veloscroll::ecode::EV_KEY, code, value);
        ui_->syn();
    }
}

void BenchMouse::emitRel(int code, int value) {
    if (ui_) {
        ui_->write(veloscroll::ecode::EV_REL, code, value);
        ui_->syn();
    }
}

void BenchMouse::pressSide() { emitKey(veloscroll::ecode::BTN_SIDE, 1); }
void BenchMouse::releaseSide() { emitKey(veloscroll::ecode::BTN_SIDE, 0); }
void BenchMouse::pressSideH() { emitKey(veloscroll::ecode::BTN_EXTRA, 1); }
void BenchMouse::releaseSideH() { emitKey(veloscroll::ecode::BTN_EXTRA, 0); }

// ---------------- OutputCounter ----------------

struct OutputCounter::Impl {
    std::shared_ptr<veloscroll::IInputDevice> dev;
    std::thread reader;
    std::atomic<bool> running{false};
    std::atomic<long> wheel{0}, hwheel{0}, passThrough{0};
};

OutputCounter::OutputCounter() : impl_(std::make_unique<Impl>()) {
    // The daemon creates its output device (veloscroll-mouse) shortly after grabbing the
    // bench-mouse, so retry for up to 10 s.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        for (const auto& path : veloscroll::listDevices()) {
            std::shared_ptr<veloscroll::IInputDevice> d;
            try {
                d = veloscroll::openRealDevice(path);
            } catch (const std::exception&) {
                continue;
            }
            if (d->name() == "veloscroll-mouse") {
                impl_->dev = d;
                ok_ = true;
                return;
            }
            try { d->close(); } catch (const std::exception&) {}
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    error_ = "could not find the daemon's output device (veloscroll-mouse)";
}

OutputCounter::~OutputCounter() { stop(); }

void OutputCounter::start() {
    if (!ok_ || impl_->reader.joinable()) return;
    impl_->running = true;
    impl_->reader = std::thread([this] {
        while (impl_->running.load()) {
            int fd = impl_->dev->fileno();
            if (fd < 0) break;
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int r = ::poll(&pfd, 1, 50);  // 50 ms so the loop can observe stop()
            if (r <= 0) continue;
            while (auto ev = impl_->dev->readOne()) {
                impl_->passThrough++;
                if (ev->type == veloscroll::ecode::EV_REL) {
                    if (ev->code == veloscroll::ecode::REL_WHEEL ||
                        ev->code == veloscroll::ecode::REL_WHEEL_HI_RES)
                        impl_->wheel++;
                    else if (ev->code == veloscroll::ecode::REL_HWHEEL ||
                             ev->code == veloscroll::ecode::REL_HWHEEL_HI_RES)
                        impl_->hwheel++;
                }
            }
        }
    });
}

void OutputCounter::stop() {
    if (!ok_) return;
    impl_->running = false;
    if (impl_->reader.joinable()) impl_->reader.join();
}

OutputCounter::Counts OutputCounter::take() {
    Counts c;
    c.wheel = impl_->wheel.exchange(0);
    c.hwheel = impl_->hwheel.exchange(0);
    c.passThrough = impl_->passThrough.exchange(0);
    return c;
}

}  // namespace vsbench
