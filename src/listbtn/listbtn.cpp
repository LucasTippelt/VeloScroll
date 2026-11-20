#include "listbtn/listbtn.h"

#include <cerrno>
#include <poll.h>
#include <iostream>
#include <string>

namespace vs = veloscroll;

int vs::runListButtonPresses(const std::string& deviceArg, StopEvent* stop) {
    // Resolve the device arg: a full path (starts with '/') or an event number.
    std::string path;
    if (!deviceArg.empty() && deviceArg[0] == '/') {
        path = deviceArg;
    } else {
        bool isInt = !deviceArg.empty();
        for (char c : deviceArg)
            if (c < '0' || c > '9') { isInt = false; break; }
        if (!isInt) {
            std::cerr << "list-button-presses: '" << deviceArg
                      << "' is neither an event number nor a device path\n";
            return 1;
        }
        path = "/dev/input/event" + deviceArg;
    }

    std::shared_ptr<IInputDevice> dev;
    try {
        dev = g.device_factory(path);
    } catch (const std::exception& exc) {
        int e = 0;
        if (auto* ee = dynamic_cast<const EvdevError*>(&exc)) e = ee->err;
        if (e == EACCES || e == EPERM)
            std::cerr << "list-button-presses: " << path
                      << ": no permission: run as root or add user to input group\n";
        else
            std::cerr << "list-button-presses: could not open " << path << ": " << exc.what() << "\n";
        return 1;
    }

    std::cout << "press the candidate side buttons; Ctrl-C to stop\n";
    std::cout.flush();
    while (!stop->isSet()) {
        int fd = dev->fileno();
        if (fd < 0) break;
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int r = ::poll(&pfd, 1, 200);  // instant wake on any event; bounded wait -> prompt Ctrl-C
        if (r < 0) break;
        if (r == 0) continue;  // timeout: keep waiting for the next press
        while (auto ev = dev->readOne()) {
            if (ev->type == ecode::EV_KEY) {  // EV_KEY only — movement/scroll events are filtered out
                std::cout << ev->code << " " << ev->value << "\n";
                std::cout.flush();
            }
        }
    }
    return 0;
}
