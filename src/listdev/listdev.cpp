#include "listdev/listdev.h"

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "config.h"

namespace vs = veloscroll;

int vs::runListDeviceNames() {
    bool found = false;
    for (const auto& path : g.list_devices_factory()) {
        std::shared_ptr<IInputDevice> d;
        try {
            d = g.device_factory(path);
        } catch (const std::exception& exc) {
            std::cerr << "list-device-names: skipping " << path << ": " << exc.what() << "\n";
            continue;
        }
        DeviceInfo info = d->info();
        char vb[16], pb[16];
        std::snprintf(vb, sizeof(vb), "%#x", info.vendor);
        std::snprintf(pb, sizeof(pb), "%#x", info.product);
        std::cout << path << " -> " << d->name() << " " << vb << " " << pb << "\n";
        found = true;
    }
    if (!found) {
        std::cerr << "list-device-names: no readable input devices\n";
        return 1;
    }
    return 0;
}
