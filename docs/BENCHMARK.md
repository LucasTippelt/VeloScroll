# Benchmark

A dev-only harness, `veloscroll-bench`, measures the daemon under deterministic workloads so the C++ rewrite can be compared against the Python baseline and tracked over time. It is **not installed**.

## What it does

`veloscroll-bench` spawns each daemon under test as a subprocess (with a temp config that matches a synthetic `bench-mouse` and enables the horizontal axis), creates a `bench-mouse` UInput device as the input source, and drives it through nine deterministic workloads. A second UInput reader discovers the daemon's `veloscroll-mouse` output device and counts the events it emits. For each workload it records:

- **CPU %** and **peak RSS** of the daemon process (sampled from `/proc`),
- **emissions** — the number of scroll events the daemon emitted (wheel / hi-res),
- **pass-through** — the number of non-scroll events forwarded,
- **latency** — the daemon's own `LATENCY_LOG` figures (`press->emit`, `crossing->emit`, tick period, `uinput_write_max`), parsed from its log.

Each workload is repeated `--iterations` times (default 3) and the median is reported.

### Workloads

| Workload | What it does |
| --- | --- |
| **idle** | No input for the duration; measures the daemon's idle CPU/RSS floor. |
| **hold** | Presses the scroll button and moves at 500 Hz to full scale, holds, then releases — the steady-state vertical scrolling path. |
| **hold_h** | The horizontal-axis twin of hold (second button, REL_X) — the `h_offset` / horizontal-wheel path. |
| **reverse** | Hold at full scale in the negative direction — the negative clamp and negative wheel output. |
| **ramp** | Holds and sweeps the offset 0 → +FULL → −FULL → … at 2000 counts/s — the rate curve across its whole range, both directions. |
| **chatter** | Rapid press/release cycles (press, move past the deadzone, hold, release, pause) — repeated press→emit and release/reset. |
| **burst** | A tight loop of 1000 relative X events — the pass-through path. |
| **burst_big** | The same at 20 000 events — peak pass-through throughput. |
| **sustained** | A full-scale hold for 3× the window — long steady-state CPU/RSS. |
| **startup** | Time from spawn to the daemon grabbing the bench-mouse. |

## Running it

Needs root or `input`-group access to `/dev/uinput` (it creates two UInput devices). On a machine without that access it prints a skip line and exits 2 (CI treats that as a pass):

```sh
cmake -B build && cmake --build build --target veloscroll-bench
./build/veloscroll-bench --daemon ./build/veloscroll --duration 10 --iterations 3 --out results.json
```

`--daemon <cmd>` is a daemon command to benchmark (the C++ binary, or `python3 /path/veloscroll.py` for the Python baseline). Repeat `--daemon` to benchmark several daemons in one run — they are run one after another through the same workload suite, and every result lands in the **single combined** `--out` file:

```sh
./build/veloscroll-bench --daemon "python=python3 /path/veloscroll.py" --daemon cpp=./build/veloscroll \
    --duration 10 --iterations 3 --out results.json
```

The optional `<label>=` prefix names a daemon in the results file (default: the command itself). The combined file is `{"daemons": [{"daemon": <label>, "command": <cmd>, "workloads": [...]}, ...]}` — one entry per daemon, one object per workload (medians over `--iterations`). The harness prints one table per daemon.

## Python vs C++ (migration baseline)

Captured once during the migration on the reference machine (see below); the raw medians live in [results.json](../results.json). The C++ daemon is tracked against this baseline by the permanent `benchmark` CI job.

| Workload | Metric | Python daemon | C++ daemon | Δ (C++ − Python) |
| --- | --- | --- | --- | --- |
| startup | ms | 672.5 | 561.1 | −111.4 |
| idle | CPU % | 0.3 | 0.2 | −0.1 |
| idle | peak RSS (KB) | 25 948 | 5 396 | −20 552 |
| hold | CPU % | 1.4 | 1.1 | −0.3 |
| hold | peak RSS (KB) | 26 044 | 5 508 | −20 536 |
| hold | emissions | 3 433 | 3 433 | 0 |
| hold | press→emit (ms) | 69.6 | 69.6 | 0.0 |
| hold | crossing→emit (ms) | 3.8 | 3.8 | 0.0 |
| hold_h | CPU % | 1.5 | 1.3 | −0.2 |
| hold_h | emissions | 3 433 | 3 433 | 0 |
| reverse | CPU % | 1.5 | 1.4 | −0.1 |
| reverse | emissions | 3 433 | 3 432 | −1 |
| ramp | CPU % | 2.8 | 2.8 | 0.0 |
| ramp | emissions | 3 339 | 3 338 | −1 |
| chatter | CPU % | 0.8 | 0.8 | 0.0 |
| chatter | emissions | 1 182 | 1 183 | +1 |
| burst | pass-through | 339 | 341 | +2 |
| burst_big | CPU % | 5.7 | 5.7 | 0.0 |
| burst_big | pass-through | 7 436 | 5 804 | −1 632 |
| sustained | CPU % | 1.0 | 0.7 | −0.3 |
| sustained | peak RSS (KB) | 26 796 | 5 852 | −20 944 |
| sustained | emissions | 11 034 | 11 033 | −1 |

Emission counts match within a single event on every workload — behavior is preserved. The C++ daemon uses ~1/5 the memory (5.4–5.9 MB vs 26 MB peak RSS) at equal or lower CPU, and starts ~110 ms faster. The burst pass-through counts are kernel-coalesced (consecutive relative events are merged in the input core), so they vary run to run and are not a behavioral difference.

### Reference machine

- **CPU:** AMD Ryzen 5 7600X (6 cores)
- **OS/kernel:** Ubuntu 26.10, Linux 7.3.0-10-generic
- **Harness:** `--duration 10 --iterations 3` (medians), daemons run as the `input`-group user

## CI

The `benchmark` job in `.github/workflows/test.yml` builds and runs `veloscroll-bench` on the C++ daemon after every push/PR. It skips (not fails) when `/dev/uinput` is unavailable or the runner lacks the permission to create a device, and posts the resulting table to the job summary.
