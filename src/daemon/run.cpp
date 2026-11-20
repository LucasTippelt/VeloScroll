#include "daemon/daemon.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

namespace veloscroll {

void syncVirtualDevice(const DeviceInfo& info) {
    auto new_id = std::make_tuple(info.vendor, info.product, info.version);
    if (g.ui && g.ui_id.has_value() && g.ui_id.value() == new_id) return;
    auto old = g.ui;
    g.ui_id = new_id;
    try {
        g.ui = g.uinput_factory(virtualMouseCaps(), g.VIRTUAL_NAME, info.vendor, info.product, info.version);
    } catch (const std::exception& exc) {
        log(0, std::string("could not create virtual mouse: ") + exc.what());
        std::exit(1);
    }
    char vb[16], pb[16];
    std::snprintf(vb, sizeof(vb), "%#x", info.vendor);
    std::snprintf(pb, sizeof(pb), "%#x", info.product);
    log(2, std::string("virtual mouse now advertises ") + vb + ":" + pb);
    if (old) {
        try { old->close(); } catch (const std::exception&) {}
    }
}

void run(const std::string& path) {
    std::shared_ptr<IInputDevice> dev;
    try {
        dev = g.device_factory(path);
    } catch (const std::exception& exc) {
        log(0, std::string("could not open ") + path + ": " + exc.what());
        return;
    }
    try {
        dev->grab();
    } catch (const std::exception& exc) {
        int e = 0;
        if (auto* ee = dynamic_cast<const EvdevError*>(&exc)) e = ee->err;
        std::lock_guard<std::mutex> lk(g.lock);
        double now = monoNow();
        auto it = g.last_fail_log.find(path);
        double last = (it != g.last_fail_log.end()) ? it->second : 0.0;
        if (now - last >= 5.0) {
            g.last_fail_log[path] = now;
            if (e == EBUSY)
                log(0, path + ": device busy: close other mouse utilities "
                            "(e.g. Logi Options+) or ensure only one instance is running");
            else
                log(0, path + ": no permission: run as root or add user to input group");
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.last_fail_log.erase(path);
    }
    syncVirtualDevice(dev->info());
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.devices[path] = dev;
        writeStateNolock();
        writeDistanceNolock();
    }
    auto stop_ev = std::make_shared<StopEvent>();
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.read_stop[path] = stop_ev;
    }
    log(1, "grabbed " + path + " " + dev->name());
    bool fd_dead = false;
    try {
        while (!stop_ev->isSet()) {
            if (!fd_dead) {
                int fd = dev->fileno();
                if (fd < 0) { fd_dead = true; continue; }
                struct pollfd pfd;
                pfd.fd = fd;
                pfd.events = POLLIN;
                pfd.revents = 0;
                int r = ::poll(&pfd, 1, 200);
                if (r < 0) { fd_dead = true; continue; }
                if (r == 0) continue;  // timeout: an idle device's release is honored within ~0.2 s
                struct stat st;
                if (::fstat(fd, &st) != 0) { fd_dead = true; continue; }
                if (!S_ISFIFO(st.st_mode) && !S_ISCHR(st.st_mode)) { fd_dead = true; continue; }
            }
            while (true) {
                auto opt = dev->readOne();
                if (!opt) break;
                InputEvent ev = *opt;
                double now_mono = getBool("LATENCY_LOG") ? monoNow() : 0.0;
                {
                    std::lock_guard<std::mutex> lk(g.lock);
                    if (getBool("LATENCY_LOG")) latInputSample(ev, now_mono);

                    bool passthrough = true;
                    int disabledBtn = is_none(g.values["DISABLED_BTN"]) ? -1 : (int)as_int(g.values["DISABLED_BTN"]);
                    int scrollBtn = (int)as_int(g.values["SCROLL_BTN"]);
                    int scrollBtnH = is_none(g.values["SCROLL_BTN_H"]) ? -1 : (int)as_int(g.values["SCROLL_BTN_H"]);

                    // [scroll-bypass] a DISABLED_BTN press edge toggles the latch; every edge is consumed.
                    if (ev.type == ecode::EV_KEY && ev.code == disabledBtn) {
                        if (ev.value == 1) {
                            g.scroll_bypass = !g.scroll_bypass;
                            if (g.scroll_bypass) {
                                g.held = false;
                                g.held_v = g.held_h = false;
                                g.offset = g.h_offset = 0;
                                g.acc_notch = 0;
                                g.ticker_reset = true;
                                if (getBool("LATENCY_LOG")) g.lat.press_ts.reset();
                            }
                            log(1, std::string("scroll bypass latched ") + (g.scroll_bypass ? "on" : "off"));
                            writeStateNolock();
                        }
                        passthrough = false;
                    } else if (ev.type == ecode::EV_KEY && !g.scroll_bypass &&
                               (ev.code == scrollBtn || ev.code == scrollBtnH)) {
                        bool is_h = (ev.code == scrollBtnH);
                        bool held_before = g.held;
                        bool tog = getBool("TOGGLE_SCROLL");
                        if (is_h && !is_none(g.values["TOGGLE_SCROLL_H"])) tog = getBool("TOGGLE_SCROLL_H");
                        if (tog) {
                            bool engaged = is_h ? g.held_h : g.held_v;
                            if (ev.value == 1 && !engaged) {
                                if (is_h) g.held_h = true; else g.held_v = true;
                                g.held = true;
                                g.mode = is_h ? "h" : "v";
                                g.offset = g.h_offset = 0;
                                g.acc_notch = 0;
                                g.ticker_reset = true;
                                if (getBool("LATENCY_LOG")) { latResetHold(); g.lat.press_ts = now_mono; }
                            } else if (ev.value == 1 && engaged) {
                                if (is_h) g.held_h = false; else g.held_v = false;
                                if (!(g.held_v || g.held_h)) {
                                    g.held = false;
                                    if (getBool("LATENCY_LOG")) g.lat.press_ts.reset();
                                } else {
                                    g.mode = g.held_v ? "v" : "h";
                                    g.offset = g.h_offset = 0;
                                    g.acc_notch = 0;
                                    g.ticker_reset = true;
                                    if (getBool("LATENCY_LOG")) { latResetHold(); g.lat.press_ts.reset(); }
                                }
                            }
                            if (g.held != held_before) { writeStateNolock(); writeDistanceNolock(); }
                        } else {
                            if (ev.value == 1) {
                                if (is_h) g.held_h = true; else g.held_v = true;
                                g.held = true;
                                g.mode = is_h ? "h" : "v";
                                g.offset = g.h_offset = 0;
                                g.acc_notch = 0;
                                g.ticker_reset = true;
                                if (getBool("LATENCY_LOG")) { latResetHold(); g.lat.press_ts = now_mono; }
                            } else if (ev.value == 0) {
                                if (is_h) g.held_h = false; else g.held_v = false;
                                if (!(g.held_v || g.held_h)) {
                                    g.held = false;
                                    if (getBool("LATENCY_LOG")) g.lat.press_ts.reset();
                                } else {
                                    g.mode = g.held_v ? "v" : "h";
                                    g.offset = g.h_offset = 0;
                                    g.acc_notch = 0;
                                    g.ticker_reset = true;
                                    if (getBool("LATENCY_LOG")) { latResetHold(); g.lat.press_ts.reset(); }
                                }
                            }
                            if (g.held != held_before) { writeStateNolock(); writeDistanceNolock(); }
                        }
                        passthrough = false;
                    } else if (ev.type == ecode::EV_KEY && ev.code == ecode::BTN_LEFT) {
                        if (ev.value == 1)
                            g.btn_left_down = true;
                        else if (ev.value == 0) {
                            g.btn_left_down = false;
                            if (g.held && getBool("LEFT_CLICK_RESET")) {
                                g.offset = g.h_offset = 0;
                                g.acc_notch = 0;
                                g.ticker_reset = true;
                            }
                        }
                        // not consumed: press/release/repeat still pass through below
                    } else if (g.held && !g.btn_left_down && ev.type == ecode::EV_REL &&
                               (ev.code == ecode::REL_X || ev.code == ecode::REL_Y)) {
                        if (g.mode == "v" && ev.code == ecode::REL_Y) {
                            g.offset = std::max(-g.FULL, std::min(g.FULL, g.offset + ev.value));
                            if (getBool("LATENCY_LOG") && !g.lat.cross_ts.has_value() &&
                                std::abs(g.offset) > g.DEADZONE)
                                g.lat.cross_ts = now_mono;
                        } else if (g.mode == "h" &&
                                   ev.code == (getBool("VERTICAL_H") ? ecode::REL_Y : ecode::REL_X)) {
                            g.h_offset = std::max(-g.FULL_H, std::min(g.FULL_H, g.h_offset + ev.value));
                            if (getBool("LATENCY_LOG") && !g.lat.cross_ts.has_value() &&
                                std::abs(g.h_offset) > g.DEADZONE_H)
                                g.lat.cross_ts = now_mono;
                        }
                        passthrough = false;
                    } else if (g.held && !g.btn_left_down && ev.type == ecode::EV_REL &&
                               (ev.code == ecode::REL_WHEEL || ev.code == ecode::REL_WHEEL_HI_RES ||
                                ev.code == ecode::REL_HWHEEL || ev.code == ecode::REL_HWHEEL_HI_RES)) {
                        passthrough = false;  // wheel while held is swallowed (except in drag mode)
                    }

                    if (passthrough) {
                        try { g.ui->writeEvent(ev); } catch (const std::exception&) {}
                    }
                }
            }
            if (fd_dead) break;
        }
    } catch (const std::exception& exc) {
        log(0, std::string("lost device ") + path + ": " + exc.what());
    }
    {
        std::lock_guard<std::mutex> lk(g.lock);
        g.devices.erase(path);
        g.read_stop.erase(path);
        writeStateNolock();
    }
    try { dev->close(); } catch (const std::exception&) {}
}

} // namespace veloscroll
