#include "listbtn/listbtn.h"

#include <csignal>
#include <iostream>
#include <string>
#include <vector>

namespace vs = veloscroll;

namespace {
vs::StopEvent* g_stop = nullptr;
void onSignal(int) {
    if (g_stop) g_stop->set();
}
}  // namespace

// Standalone replacement for the inline snippet in README "Finding your device name & activation
// button": prints every key event (code value) a device emits while you press its buttons.
int main(int argc, char* argv[]) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty()) {
        std::cerr << "list-button-presses: error: the following arguments are required: "
                     "EVENT_NUMBER_OR_PATH\n";
        return 2;
    }
    vs::StopEvent stop;
    g_stop = &stop;
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    return vs::runListButtonPresses(args[0], &stop);
}
