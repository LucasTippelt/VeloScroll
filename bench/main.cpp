#include "bench/bench.h"

#include <iostream>
#include <string>
#include <vector>

// veloscroll-bench: dev-only benchmark harness. Drives the daemons under test as subprocesses
// under deterministic uinput workloads. Needs root or input-group + /dev/uinput access.
//
//   veloscroll-bench --daemon [<label>=]<cmd> [--daemon ...] [--out results.json]
//                    [--duration N] [--iterations N]
//
// <cmd> is a daemon command, e.g. "python3 /path/veloscroll.py" or "/path/veloscroll".
// Repeat --daemon to benchmark several daemons in one run; every result lands in the single
// combined --out file. The optional <label>= prefix names the daemon in the results file
// (default: the command itself).
int main(int argc, char* argv[]) {
    vsbench::BenchConfig cfg;
    std::vector<std::string> args(argv + 1, argv + argc);
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a == "--daemon") {
            if (i + 1 >= args.size()) { std::cerr << "veloscroll-bench: --daemon needs a value\n"; return 2; }
            std::string v = args[++i];
            vsbench::DaemonSpec spec;
            size_t eq = v.find('=');
            if (eq != std::string::npos && eq > 0) {
                spec.label = v.substr(0, eq);
                spec.cmd = v.substr(eq + 1);
            } else {
                spec.label = v;
                spec.cmd = v;
            }
            cfg.daemons.push_back(std::move(spec));
        } else if (a == "--out") {
            if (i + 1 >= args.size()) { std::cerr << "veloscroll-bench: --out needs a value\n"; return 2; }
            cfg.outPath = args[++i];
        } else if (a == "--duration") {
            if (i + 1 >= args.size()) { std::cerr << "veloscroll-bench: --duration needs a value\n"; return 2; }
            cfg.duration = std::stod(args[++i]);
        } else if (a == "--iterations") {
            if (i + 1 >= args.size()) { std::cerr << "veloscroll-bench: --iterations needs a value\n"; return 2; }
            cfg.iterations = std::stoi(args[++i]);
        } else {
            std::cerr << "veloscroll-bench: unrecognized argument: " << a << "\n";
            return 2;
        }
    }
    if (cfg.daemons.empty()) {
        std::cerr << "veloscroll-bench: --daemon <cmd> is required\n";
        return 2;
    }
    return vsbench::runBenchmark(cfg);
}
