// Subprocess probe for the startup-matrix e2e tier. Runs the daemon's startup block
// (load/check/apply) with VELOSCROLL_CONFIG set by the caller, then prints every effective
// daemon key as JSON: VALUES {"NAME_MATCH": "Fallback", ...}. DEVICE_MATCH pairs serialize as
// lists. Exits 1 via the daemon's own startup block when the config is broken (before any
// thread or device access).
#include "config.h"

#include <iostream>

int main() {
    veloscroll::startup();  // exits(1) on config error
    std::string json = "{";
    auto keys = veloscroll::daemonKeys();
    for (size_t i = 0; i < keys.size(); i++) {
        if (i) json += ", ";
        json += "\"" + keys[i] + "\": " + veloscroll::json(veloscroll::g.values.at(keys[i]));
    }
    json += "}";
    std::cout << "VALUES " << json << std::endl;
    std::cout.flush();
    return 0;
}
