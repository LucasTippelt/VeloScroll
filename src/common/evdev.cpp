#include "evdev.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstring>
#include <algorithm>
#include <system_error>

#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>

// linux/input.h defines EV_*/REL_*/BTN_* as #define macros, which would textually replace the
// ecode:: members below (ecode::BTN_LEFT -> ecode::272). Undef the colliding constants so the
// ecode:: namespace (the canonical source for the rest of the codebase) resolves cleanly. The
// ioctl constants (EVIOCG*, UI_*, SYN_REPORT, INPUT_MAX_BITS) are kept.
#undef EV_SYN
#undef EV_KEY
#undef EV_REL
#undef EV_ABS
#undef EV_MSC
#undef REL_X
#undef REL_Y
#undef REL_HWHEEL
#undef REL_WHEEL
#undef REL_WHEEL_HI_RES
#undef REL_HWHEEL_HI_RES
#undef BTN_LEFT
#undef BTN_RIGHT
#undef BTN_MIDDLE
#undef BTN_SIDE
#undef BTN_EXTRA
#undef BTN_FORWARD
#undef BTN_BACK
#undef BTN_TASK

// Not defined by this kernel header; the standard capability-bitmap width.
#ifndef INPUT_MAX_BITS
#define INPUT_MAX_BITS 256
#endif

namespace veloscroll {

namespace {
struct BtnName { const char* name; int code; };
const BtnName kBtnNames[] = {
    {"BTN_LEFT", ecode::BTN_LEFT}, {"BTN_RIGHT", ecode::BTN_RIGHT}, {"BTN_MIDDLE", ecode::BTN_MIDDLE},
    {"BTN_SIDE", ecode::BTN_SIDE}, {"BTN_EXTRA", ecode::BTN_EXTRA}, {"BTN_FORWARD", ecode::BTN_FORWARD},
    {"BTN_BACK", ecode::BTN_BACK}, {"BTN_TASK", ecode::BTN_TASK},
    {"BTN_0", 0x100}, {"BTN_1", 0x101}, {"BTN_2", 0x102}, {"BTN_3", 0x103}, {"BTN_4", 0x104},
    {"BTN_5", 0x105}, {"BTN_6", 0x106}, {"BTN_7", 0x107}, {"BTN_8", 0x108}, {"BTN_9", 0x109},
    {"BTN_A", 0x130}, {"BTN_B", 0x131}, {"BTN_C", 0x132}, {"BTN_X", 0x133}, {"BTN_Y", 0x134},
    {"BTN_Z", 0x135}, {"BTN_MODE", 0x13f},
};
} // namespace

int btnCodeByName(const std::string& name) {
    for (const auto& b : kBtnNames)
        if (name == b.name) return b.code;
    return -1;
}

std::string btnNameByCode(int code) {
    for (const auto& b : kBtnNames)
        if (code == b.code) return b.name;
    return "";
}

// ---------------- real input device ----------------

class RealInputDevice : public IInputDevice {
public:
    explicit RealInputDevice(const std::string& path) : path_(path) {
        fd_ = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            int e = errno;
            throw EvdevError(std::strerror(e), e);
        }
        struct input_id id = {};
        if (ioctl(fd_, EVIOCGID, &id) >= 0) {
            info_.vendor = id.vendor;
            info_.product = id.product;
            info_.version = id.version;
        }
        char namebuf[256] = {0};
        if (ioctl(fd_, EVIOCGNAME(sizeof(namebuf)), namebuf) >= 0)
            info_.name = namebuf;
        caps_ = readCaps();
    }
    ~RealInputDevice() override { close(); }

    void grab() override {
        if (ioctl(fd_, EVIOCGRAB, 1) < 0) {
            int e = errno;
            throw EvdevError(std::strerror(e), e);
        }
    }
    void ungrab() override {
        if (fd_ >= 0) ioctl(fd_, EVIOCGRAB, 0);
    }
    void close() override {
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    }
    int fileno() const override { return fd_; }

    std::optional<InputEvent> readOne() override {
        if (fd_ < 0) return std::nullopt;
        struct input_event ev;
        ssize_t n = ::read(fd_, &ev, sizeof(ev));
        if (n == static_cast<ssize_t>(sizeof(ev))) {
            InputEvent out;
            out.type = ev.type;
            out.code = ev.code;
            out.value = ev.value;
            out.sec = static_cast<int>(ev.time.tv_sec);
            out.usec = static_cast<int>(ev.time.tv_usec);
            return out;
        }
        return std::nullopt; // EAGAIN / drained / closed
    }

    std::string name() const override { return info_.name; }
    std::string path() const override { return path_; }
    DeviceInfo info() const override { return info_; }
    CapSet capabilities() const override { return caps_; }

private:
    CapSet readCaps() {
        CapSet c;
        for (int t : {ecode::EV_SYN, ecode::EV_KEY, ecode::EV_REL, ecode::EV_ABS, ecode::EV_MSC}) {
            unsigned long buf[(INPUT_MAX_BITS + 7) / 8] = {0};
            if (ioctl(fd_, EVIOCGBIT(t, sizeof(buf)), buf) < 0) continue;
            std::vector<int> codes;
            for (int i = 0; i < INPUT_MAX_BITS; ++i)
                if (buf[i / 8] & (1u << (i % 8))) codes.push_back(i);
            c[t] = std::move(codes);
        }
        return c;
    }

    std::string path_;
    int fd_ = -1;
    DeviceInfo info_;
    CapSet caps_;
};

// ---------------- real uinput ----------------

class RealUInput : public IUInput {
public:
    RealUInput(const CapSet& caps, const std::string& name, int vendor, int product, int version) {
        fd_ = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            int e = errno;
            throw EvdevError(std::strerror(e), e);
        }
        for (auto& [type, codes] : caps) {
            if (ioctl(fd_, UI_SET_EVBIT, type) < 0) { fail(); return; }
            for (int c : codes) {
                int bit_ioctl = (type == ecode::EV_KEY) ? UI_SET_KEYBIT
                                   : (type == ecode::EV_REL) ? UI_SET_RELBIT
                                   : (type == ecode::EV_ABS) ? UI_SET_ABSBIT
                                   : UI_SET_MSCBIT;
                if (ioctl(fd_, bit_ioctl, c) < 0) { fail(); return; }
            }
        }
        ioctl(fd_, UI_SET_EVBIT, ecode::EV_SYN);
        struct uinput_setup usetup;
        std::memset(&usetup, 0, sizeof(usetup));
        std::strncpy(usetup.name, name.c_str(), sizeof(usetup.name) - 1);
        usetup.id.bustype = BUS_USB;
        usetup.id.vendor = static_cast<unsigned short>(vendor);
        usetup.id.product = static_cast<unsigned short>(product);
        usetup.id.version = static_cast<unsigned short>(version);
        ioctl(fd_, UI_DEV_SETUP, &usetup);
        if (ioctl(fd_, UI_DEV_CREATE, &usetup) < 0) { fail(); return; }
        created_ = true;
    }
    ~RealUInput() override { close(); }

    void write(int type, int code, int value) override {
        if (fd_ < 0) return;
        struct input_event ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.type = type; ev.code = code; ev.value = value;
        ::write(fd_, &ev, sizeof(ev));
    }
    void writeEvent(const InputEvent& ev) override {
        if (fd_ < 0) return;
        struct input_event e;
        std::memset(&e, 0, sizeof(e));
        e.type = ev.type; e.code = ev.code; e.value = ev.value;
        e.time.tv_sec = ev.sec; e.time.tv_usec = ev.usec;
        ::write(fd_, &e, sizeof(e));
    }
    void syn() override {
        if (fd_ < 0) return;
        struct input_event ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.type = ecode::EV_SYN; ev.code = SYN_REPORT; ev.value = 0;
        ::write(fd_, &ev, sizeof(ev));
    }
    void close() override {
        if (fd_ < 0) return;
        if (created_) { ioctl(fd_, UI_DEV_DESTROY, 0); created_ = false; }
        ::close(fd_);
        fd_ = -1;
    }

private:
    void fail() {
        int e = errno;
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
        throw EvdevError(std::strerror(e), e);
    }
    int fd_ = -1;
    bool created_ = false;
};

std::shared_ptr<IInputDevice> openRealDevice(const std::string& path) {
    return std::make_shared<RealInputDevice>(path);
}

std::shared_ptr<IUInput> createRealUInput(const CapSet& caps, const std::string& name,
                                          int vendor, int product, int version) {
    return std::make_shared<RealUInput>(caps, name, vendor, product, version);
}

std::vector<std::string> listDevices() {
    std::vector<std::string> out;
    DIR* d = ::opendir("/dev/input");
    if (d) {
        struct dirent* ent;
        while ((ent = ::readdir(d)) != nullptr) {
            std::string n = ent->d_name;
            if (n.rfind("event", 0) == 0) out.push_back("/dev/input/" + n);
        }
        ::closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

CapSet virtualMouseCaps() {
    CapSet c;
    for (int code = 0x100; code <= 0x11f; ++code) c[ecode::EV_KEY].push_back(code);
    c[ecode::EV_REL] = {ecode::REL_X, ecode::REL_Y, ecode::REL_WHEEL, ecode::REL_HWHEEL,
                        ecode::REL_WHEEL_HI_RES, ecode::REL_HWHEEL_HI_RES};
    return c;
}

} // namespace veloscroll
