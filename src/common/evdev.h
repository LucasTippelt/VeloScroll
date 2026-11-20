#ifndef VELOSCROLL_EVDEV_H
#define VELOSCROLL_EVDEV_H

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace veloscroll {

// Carries the errno of a failed evdev operation (mirrors Python OSError.errno).
class EvdevError : public std::runtime_error {
public:
    int err = 0;
    EvdevError(const std::string& msg, int e) : std::runtime_error(msg), err(e) {}
};

// evdev event type / code constants (mirror evdev.ecodes).
namespace ecode {
constexpr int EV_SYN = 0x00;
constexpr int EV_KEY = 0x01;
constexpr int EV_REL = 0x02;
constexpr int EV_ABS = 0x03;
constexpr int EV_MSC = 0x04;

constexpr int REL_X = 0x00;
constexpr int REL_Y = 0x01;
constexpr int REL_HWHEEL = 0x06;
constexpr int REL_WHEEL = 0x08;
constexpr int REL_WHEEL_HI_RES = 0x0b;   // 11
constexpr int REL_HWHEEL_HI_RES = 0x0c;  // 12

constexpr int BTN_LEFT = 0x110;    // 272
constexpr int BTN_RIGHT = 0x111;   // 273
constexpr int BTN_MIDDLE = 0x112;  // 274
constexpr int BTN_SIDE = 0x113;    // 275
constexpr int BTN_EXTRA = 0x114;   // 276
constexpr int BTN_FORWARD = 0x115; // 277
constexpr int BTN_BACK = 0x116;    // 278
constexpr int BTN_TASK = 0x117;    // 279
} // namespace ecode

// Resolve an ecodes symbol name (e.g. "BTN_SIDE") to its code; -1 if unknown.
int btnCodeByName(const std::string& name);
// Reverse map: code -> "BTN_*" name (empty if none).
std::string btnNameByCode(int code);

struct InputEvent {
    int type = 0;
    int code = 0;
    int value = 0;
    int sec = 0;    // kernel timestamp, wall-clock domain
    int usec = 0;
};

struct DeviceInfo {
    int vendor = 0;
    int product = 0;
    int version = 0;
    std::string name;
};

using CapSet = std::map<int, std::vector<int>>; // type -> codes

// Injectable input device (production = real /dev/input fd; tests = FakeDev).
class IInputDevice {
public:
    virtual ~IInputDevice() = default;
    virtual void grab() = 0;
    virtual void ungrab() = 0;
    virtual void close() = 0;
    virtual int fileno() const = 0;
    // Non-blocking single read; nullopt when the queue is drained.
    virtual std::optional<InputEvent> readOne() = 0;
    virtual std::string name() const = 0;
    virtual std::string path() const = 0;
    virtual DeviceInfo info() const = 0;
    virtual CapSet capabilities() const = 0;
};

// Injectable virtual output device (production = /dev/uinput; tests = FakeUI recorder).
class IUInput {
public:
    virtual ~IUInput() = default;
    virtual void write(int type, int code, int value) = 0;
    virtual void writeEvent(const InputEvent& ev) = 0;
    virtual void syn() = 0;
    virtual void close() = 0;
};

using DeviceFactory = std::function<std::shared_ptr<IInputDevice>(const std::string& path)>;
using UInputFactory = std::function<std::shared_ptr<IUInput>(const CapSet& caps, const std::string& name,
                                                             int vendor, int product, int version)>;

// Real ioctl-backed implementations.
std::shared_ptr<IInputDevice> openRealDevice(const std::string& path);
std::shared_ptr<IUInput> createRealUInput(const CapSet& caps, const std::string& name,
                                          int vendor, int product, int version);
// All /dev/input/event* nodes (sorted).
std::vector<std::string> listDevices();

// The daemon's virtual-mouse capability set (EV_KEY 0x100-0x11F + the six REL wheel/axis codes).
CapSet virtualMouseCaps();

} // namespace veloscroll

#endif // VELOSCROLL_EVDEV_H
