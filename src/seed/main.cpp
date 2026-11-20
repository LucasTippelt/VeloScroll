#include "seed/seed.h"

#include "config.h"

namespace vs = veloscroll;

int main(int argc, char* argv[]) {
    // The import-time config load/check/apply (port of `import veloscroll` in the Python helper):
    // fails fast on a broken config before any device/file access.
    vs::startup();
    std::vector<std::string> args(argv + 1, argv + argc);
    return vs::seed::run(args);
}
