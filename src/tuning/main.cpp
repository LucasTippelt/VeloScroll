#include "tuning/tuning.h"

#include <cerrno>
#include <csignal>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace vs = veloscroll;
namespace vt = veloscroll::tuning;

namespace {

void onSignal(int) {
    vs::g.stop.set();
}

struct SetupError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::shared_ptr<vs::IUInput> makeUi(const std::shared_ptr<vs::IInputDevice>& dev) {
    try {
        return vs::g.uinput_factory(vs::virtualMouseCaps(), vs::g.VIRTUAL_NAME, dev->info().vendor,
                                    dev->info().product, dev->info().version);
    } catch (const std::exception& exc) {
        throw SetupError(
            std::string("could not create the pass-through virtual mouse at /dev/uinput: ") + exc.what());
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    // --config PATH (the explicit flag wins over the env var, like the Python helper).
    std::string configPath;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--config") {
            if (i + 1 >= argc) {
                std::cerr << "veloscroll-tuning-helper: error: argument --config: expected one argument\n";
                return 2;
            }
            configPath = argv[++i];
        } else {
            std::cerr << "veloscroll-tuning-helper: error: unrecognized arguments: " << a << "\n";
            return 2;
        }
    }
    if (!configPath.empty()) vs::g.CONFIG_PATH = configPath;

    // The import-time config load/check/apply (port of `import veloscroll`): fails fast on a
    // broken config before any device/file access.
    vs::startup();

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    if (vs::g.cfg_load_info.has_value()) {
        std::cout << "config: " << vs::g.cfg_load_info->first << " (" << vs::g.cfg_load_info->second
                  << " override(s))\n";
    } else {
        std::cout << "config: built-in defaults — no config.ini at " << vs::g.CONFIG_PATH << "\n";
    }
    std::cout << "note: inch readouts are only as good as the DPI key (DPI = "
              << vt::num(vs::getDouble("DPI")) << ")\n";

    std::vector<std::pair<std::string, std::shared_ptr<vs::IInputDevice>>> devs;
    std::shared_ptr<vs::IUInput> ui;
    std::vector<std::shared_ptr<vs::ManagedThread>> threads;
    int code = 0;
    try {
        auto matches = vt::waitForMatches(&vs::g.stop);
        if (!matches) {
            code = 130;  // Ctrl-C while waiting for a device
        } else {
            for (const auto& path : *matches) {  // grab every matching device (like the daemon)
                std::shared_ptr<vs::IInputDevice> dev;
                try {
                    dev = vs::g.device_factory(path);
                } catch (const std::exception& exc) {
                    int e = 0;
                    if (auto* ee = dynamic_cast<const vs::EvdevError*>(&exc)) e = ee->err;
                    if (e == EACCES || e == EPERM)
                        throw SetupError(path + ": no permission: run as root or add user to input group");
                    throw SetupError("could not open " + path + ": " + exc.what());
                }
                try {
                    dev->grab();
                } catch (const std::exception& exc) {
                    int e = 0;
                    if (auto* ee = dynamic_cast<const vs::EvdevError*>(&exc)) e = ee->err;
                    if (e == EBUSY)
                        throw SetupError(path + ": device busy — sudo systemctl stop veloscroll, "
                                               "then re-run this helper");
                    throw SetupError(path + ": no permission: run as root or add user to input group");
                }
                devs.emplace_back(path, dev);
            }
            ui = makeUi(devs[0].second);

            for (const auto& [path, dev] : devs)
                std::cout << "grabbed " << path << " " << dev->name() << "\n";
            std::string dz_h, full_h;
            if (!vs::is_none(vs::g.values["DEADZONE_IN_H"]))
                dz_h = "= " + vt::num(vs::getDouble("DEADZONE_IN_H")) + " in (" +
                       vt::num(vs::g.DEADZONE_H) + " counts)";
            else
                dz_h = "falls back to vertical";
            if (!vs::is_none(vs::g.values["FULL_IN_H"]))
                full_h = "= " + vt::num(vs::getDouble("FULL_IN_H")) + " in (" +
                         vt::num(vs::g.FULL_H) + " counts)";
            else
                full_h = "falls back to vertical";
            std::cout << "DEADZONE_IN = " << vt::num(vs::getDouble("DEADZONE_IN")) << " in ("
                      << vt::num(vs::g.DEADZONE) << " counts) | FULL_IN = "
                      << vt::num(vs::getDouble("FULL_IN")) << " in (" << vt::num(vs::g.FULL)
                      << " counts)\n";
            std::cout << "DEADZONE_IN_H " << dz_h << " | FULL_IN_H " << full_h << "\n";
            std::string btn = vs::btnNameByCode((int)vs::as_int(vs::g.values["SCROLL_BTN"]));
            std::cout << "SCROLL_BTN = " << (btn.empty() ? "" : btn + " / ")
                      << vs::as_int(vs::g.values["SCROLL_BTN"]) << "\n";
            if (vs::is_none(vs::g.values["SCROLL_BTN_H"]))
                std::cout << "SCROLL_BTN_H = none (horizontal scrolling disabled)\n";
            else {
                std::string bth = vs::btnNameByCode((int)vs::as_int(vs::g.values["SCROLL_BTN_H"]));
                std::cout << "SCROLL_BTN_H = " << (bth.empty() ? "" : bth + " / ")
                          << vs::as_int(vs::g.values["SCROLL_BTN_H"]) << "\n";
            }
            std::cout << "hold the button and move; Ctrl-C quits\n";

            for (const auto& [path, dev] : devs)
                threads.push_back(std::make_shared<vs::ManagedThread>(
                    [path, dev, ui]() { vt::reader(path, dev, ui, &vs::g.stop); }));
            threads.push_back(std::make_shared<vs::ManagedThread>([]() { vt::reloadPoller(&vs::g.stop); }));
            while (!vs::g.stop.isSet()) vs::g.stop.wait(60.0);  // block until Ctrl-C / SIGTERM
        }
    } catch (const SetupError& exc) {
        std::cerr << "veloscroll-tuning-helper: " << exc.what() << "\n";
        code = 1;
    }
    // Release every grab so the mouse is immediately usable again; let "lost device" lines land
    // before the reminder.
    for (const auto& [path, dev] : devs) {
        try { dev->ungrab(); } catch (const std::exception&) {}
        try { dev->close(); } catch (const std::exception&) {}
    }
    if (ui) {
        try { ui->close(); } catch (const std::exception&) {}
    }
    for (auto& t : threads) t->join();
    std::cout << "veloscroll is not running — restart when done: sudo systemctl start veloscroll\n";
    std::cout.flush();
    return code;
}
