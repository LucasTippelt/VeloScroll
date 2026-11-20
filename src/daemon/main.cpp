#include "daemon/daemon.h"

namespace vs = veloscroll;

int main() {
    vs::startup();  // load/check/apply config + log "config loaded"; exits(1) on a config error
    vs::g.state_writing = true;  // this process runs the daemon loop: state writes are allowed from here on
    vs::writeState();            // startup document (effective values, reload health)
    vs::writeDistance();         // idle distance document at startup when DISTANCE_FILE is on
    auto ticker_t = std::make_shared<vs::ManagedThread>([]() { vs::ticker(); });
    auto sup_t = std::make_shared<vs::ManagedThread>([]() { vs::supervisor(); });
    // Block until stopped (production: forever, until the process is signalled).
    while (!vs::g.stop.isSet()) vs::g.stop.wait(60.0);
    return 0;
}
