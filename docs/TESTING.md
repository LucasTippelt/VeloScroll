# Testing — running and understanding the test suite

There are two suites. The **C++ suite** (GoogleTest, built by CMake) covers the daemon and the four helper programs — `veloscroll`, `veloscroll_seed`, `veloscroll_tuning_helper`, `ListDeviceNames`, `ListButtonPresses` — across three tiers, needs **no mouse, no uinput device and no root**, and never modifies product code or `/etc/veloscroll/config.ini` — every test points the daemon at temp files or fakes. The **Python suite** (pytest) covers the one program that stays Python, `veloscroll_preset.py`.

## Running the tests

**C++ suite** (the daemon + helpers) — build with CMake, run with ctest:

```sh
cmake -B build
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure     # everything (~35 s; the hot-reload e2e test is ~18 s of that)
./build/veloscroll-tests --gtest_filter='*ScrollBypass*'   # one gtest filter
```

**Python suite** (the preset) — pytest from the repo root:

```sh
pip install -r requirements-dev.txt        # standard route (also what CI does)
python3 -m pytest tests/ --tb=short        # the preset tests only
```

The CI workflow `.github/workflows/test.yml` runs the C++ suite via `ctest` and the preset suite via `python3 -m pytest tests/ --tb=short` on ubuntu-latest.

## How it is organized

| Tier | What runs | Hardware | Purpose |
| --- | --- | --- | --- |
| **Unit** (`test_config_parse`, `test_check_config`, `test_latency_model`, `test_seed_backend`, `test_tuning_helper_units`, `test_list_scripts`) | Pure functions in isolation; fake `busctl`/subprocess for the seed backend | none | Pin parse rules, validation messages, ramp math and CLI helpers line-for-line |
| **Integration** (`test_daemon_scroll`, `test_daemon_scroll_bypass`, `test_daemon_toggle_dualaxis`, `test_hot_reload_state`, `test_supervisor`) | The real daemon code in-process: its actual `run()` event loop, ticker, `maybeReload()` and `supervisor()`, driven by fake evdev input devices with a recording UInput (`tests/fakes.h`) | faked | Pin daemon behavior — notch math, held-event swallowing, scroll-bypass latch, toggle/dual-axis rules, reload semantics |
| **E2E** (`test_startup_matrix`, `test_hot_reload_e2e`, `test_seed_cli`, `test_docs_links`) | The real programs as subprocesses (or `main()` in-process for the seed CLI), against temp config files and a live daemon process | none (the e2e daemon uses an unmatchable `NAME_MATCH`, so it never grabs a device) | Pin what a user actually sees: startup output, exit codes, stdout/stderr strings, files created on disk |

The Python preset suite (`test_preset_cli`, `test_preset_ops`) is a separate, smaller tier described below.

## C++ test files — what each test does

The C++ tests live in `tests/test_*.cpp`, are built into the single `veloscroll-tests` binary, and run under GoogleTest. Test names carry over from the original Python suite.

### Unit tier

**`tests/test_config_parse.cpp`** — the ini parser and `loadConfig()`:
- NAME_MATCH is taken verbatim (spaces, empty string included)
- DEVICE_MATCH accepts hex pairs, decimal pairs (comma or space separated), a `/…/…` path string and `none`; bare numbers, garbage and 3-token lines raise a config error
- button keys accept ecodes symbol names (`BTN_SIDE`) and decimals; `none` is allowed for DISABLED_BTN/SCROLL_BTN_H but rejected for SCROLL_BTN; unknown symbols are errors
- booleans parse true/false/yes/no/on/off/1/0 case-insensitively; anything else (including empty and `2`) is an error
- TOGGLE_SCROLL_H / INVERT_H — booleans plus `none` → None (runtime fallback to the vertical value; INVERT_H falls back to INVERT, TOGGLE_SCROLL_H to TOGGLE_SCROLL)
- LOG_LEVEL — integer 0..3 only
- each of the six `*_H` ramp keys accepts a number or `none`
- DPI/TICK/rate/curve/smooth keys parse as float; malformed numbers are errors
- no config file → all built-in defaults, no error; an empty value means "default applies" and is not counted as an override
- unknown sections/keys log a warning but known keys in the same file still apply
- broken INI structure surfaces as one config error naming the file; several bad values are collected into a single error joined with `"; "`

**`tests/test_check_config.cpp`** — semantic validation with exact error strings:
- the shipped defaults pass
- one case per scalar range rule (DPI, MIN_RATE, MAX_RATE≥MIN_RATE, DEADZONE_IN>0, FULL_IN>DEADZONE_IN, CURVE>0, OUT_SMOOTH∈(0,1]) asserting the exact message
- boundaries are inclusive where intended (MAX_RATE==MIN_RATE, OUT_SMOOTH=1.0)
- cross-axis checks use *effective* values after `_H` → vertical fallback
- SCROLL_BTN_H and DISABLED_BTN must differ from each other and from SCROLL_BTN
- strict types: real ints (bools rejected) for buttons, real bools for TOGGLE_SCROLL/TOGGLE_SCROLL_H/INVERT_H/VERTICAL_H/LEFT_CLICK_RESET/LATENCY_LOG
- pair/path/None rules; NAME_MATCH must be non-empty when DEVICE_MATCH is None; LOG_LEVEL range/type errors

**`tests/test_latency_model.cpp`** — the latency model line and LATENCY_LOG windowing:
- the printed model matches hand-computed tick/tau/63%/95% values at defaults
- OUT_SMOOTH=1 (tau→TICK) doesn't divide by zero
- huge deadzones report the ">50 ticks" cap instead of a giant number
- "tick" vs "ticks" pluralization
- percentage rounding (banker's) over all 0..100 window sizes
- no input → no line; timer ticks alone don't count as activity
- a full window produces the segment layout with its monotonicity invariants
- the uinput segment prints only when > 0
- timestamp edge cases in sample intake (zero ts, stale offset recalibration exactly once, one-shot disable warning)

**`tests/test_seed_backend.cpp`** — `veloscroll_seed`'s discovery + KdePlasmaBackend with a fake `busctl`:
- parsing `ID_BUS/vendor/product/version` from sysfs uevent data (hex or decimal, malformed lines rejected)
- mouse discovery: no match, ambiguous lists, tie-break on an existing kcminputrc group, missing IDs, the `--name` override, and self-exclusion of veloscroll's own virtual device
- the seed operation: fresh file, missing source group, copy excluding `Enabled=` with a `.bak-*` backup, idempotency, stale-key removal, pruning (incl. 0 = disabled no-op), and the no-D-Bus note
- `--apply-only` never rewrites kcminputrc
- `--remove-stale-config` only deletes groups with foreign USB IDs (with MAX_BACKUPS=0 it still cleans up, just without writing a backup)
- the exact `busctl --user … Set value` / `get-property` argv sequence (including property indices) and every failure mode
- `main()` wiring: root refusal, DE_WM registry check, report output format

**`tests/test_tuning_helper_units.cpp`** — the pure helpers of `veloscroll_tuning_helper`:
- number formatting in helper lines (ints stay ints, floats capped at 4 decimals)
- displayed offset and direction labels per axis/mode/INVERT (`(rightwards)`, `(upwards)`…)
- the ramp math mirrors the daemon's: zero in the deadzone, exactly MAX_RATE at full scale, monotonic, `_H` fallback and derived counts
- live milestone lines for both axes (incl. VERTICAL_H flipping the label)
- end-of-hold summary edge cases; state machine reset after release
- the `[####----]` gauge rendering

**`tests/test_list_scripts.cpp`** — `ListDeviceNames` and `ListButtonPresses`:
- output format, graceful skip of unreadable nodes (permission error → stderr note), exit 1 when nothing is readable
- argument handling (`3` → `/dev/input/event3`), the "no permission" hint, and a clean Ctrl-C exit

### Integration tier (real daemon code, faked hardware)

**`tests/test_daemon_scroll.cpp`** — the real `run()` loop + ticker with fake input:
- full-scale motion; asserts the exact telescoping invariant `coarse*120 + acc == hi-res total` for every prefix of writes
- sub-deadzone movement produces zero OS events; accumulated offset never exceeds FULL counts
- INVERT and sign of emitted wheel codes; INVERT_H fallback vs explicit override per axis
- held horizontal button: REL_X drives REL_HWHEEL with the same notch invariant
- VERTICAL_H: up/down movement in H mode emits vertical wheel codes only, using the `_H` ramp values
- free state passes every REL and wheel event through verbatim; held state swallows REL_X/REL_Y (frozen cursor) while the model's own wheel events still go out; after release everything passes again — exact write-list equality
- the Scroll Bypass key (DISABLED_BTN) is consumed in both latch states, including repeats and while a session is held; other buttons pass through untouched
- no further emission after the hold ends, even with more motion
- real startup path prints `config loaded from <path> (N override(s))`; grab log line and the virtual device advertising the grabbed mouse's USB IDs
- left held mid-session: REL movement and physical wheel pass through to the virtual cursor while velocity output stays paused; offset accumulation freezes at its clamped value
- releasing left mid-session resets the origin (or keeps the FULL-scale distance when `LEFT_CLICK_RESET = false`); left pressed before the session starts arms drag mode immediately

**`tests/test_daemon_scroll_bypass.cpp`** — the Scroll Bypass latch (repurposed `DISABLED_BTN`, v2.1.0):
- always starts false per daemon start; press edges toggle, release/repeat are no-ops while latched
- while ON: scroll buttons (both axes), REL_X/REL_Y and all four wheel codes pass through verbatim with zero velocity output even when motion follows a "held" scroll button
- unlatching restores normal hold-to-scroll on the next fresh press edge
- latch-on mid-session drops it fresh; a still-held-down scroll button does not re-arm on latch-off; the next fresh press starts clean with emissions from a fresh origin
- the state document's additive `bypass` field flips false→true→false across toggles; the `values` dict shape is unchanged
- hot-reloading DISABLED_BTN while latched (rebind or none) clears the latch with a level-2 log line; after none the old key passes through verbatim

**`tests/test_daemon_toggle_dualaxis.cpp`** — toggle latches and dual-axis rules:
- a toggled button latches on press; release edges and key-repeat don't retrigger
- TOGGLE_SCROLL_H fallback vs explicit override per axis
- releasing one axis while the other stays held reactivates the remaining axis with *fresh* accumulators (D3 rule), observed on a full state snapshot
- engaging via toggle clears offset/accumulator/ticker-reset (D5 rule)
- after an axis switch the rate restarts from zero: first emission small, next ones at steady-state size

**`tests/test_hot_reload_state.cpp`** — in-process `maybeReload()` + `applyValues()`:
- first reload applies; an unchanged file logs nothing
- exact `config reloaded: K old->new, …` lines (floats stay floats)
- mtime-only changes are ignored
- a rejected parse is logged once and *not* retried while the file stays put (stat advances before parsing)
- semantic failures reject with every error joined by `"; "`
- deletion logs one em-dash notice, then silence until the file returns
- turning LATENCY_LOG on resets the timing epoch and prints the model line; changing TICK/OUT_SMOOTH/MIN_RATE reprints the model with the new numbers
- D7 rule: swapping any engagement key clears a stuck held state, all accumulators and the stale `btn_left_down` drag flag

**`tests/test_supervisor.cpp`** — the device watcher thread:
- an exception inside the scan logs level-0 `scan failed:` and neither starts nor stops anything
- a matching device gets its run() thread; dropping out of the match set closes it
- a crashed daemon thread is reaped and restarted on the next iteration
- first scan with no matches logs `no matching device yet — waiting`

### E2E tier (real programs as subprocesses)

**`tests/test_startup_matrix.cpp`** — runs the daemon's real startup block in a fresh subprocess via the `veloscroll-probe` helper, which prints the effective values of all 30 daemon keys:
- no file → exactly the built-in defaults, no "config loaded" line
- a partial ini overlays only its keys and reports `(3 override(s))`
- parse errors, check_config errors and broken INI structure each exit 1 with the exact `config error: …` message before any device access
- warnings only; startup succeeds with known keys applied
- every DEVICE_MATCH syntax end-to-end (hex pair, decimal pair, path string, `none` fallback to NAME_MATCH, bare number rejected)
- button parsing end-to-end (symbol → 276, decimal pass-through, `none` rules)

**`tests/test_hot_reload_e2e.cpp`** — the real daemon as a subprocess with an unmatchable NAME_MATCH (it never grabs anything):
- six phases against its live log: startup report → live change applies within ~2 s (`config reloaded: CURVE 0.5->0.6`) → malformed parse rejected once and *not retried* across two full scan cycles (4.5 s idle) → fix reloads from the kept value → deleting the file logs `config file missing — keeping current values` exactly once → recreating resumes normal reloads; SIGTERM cleanup is asserted

**`tests/test_seed_cli.cpp`** — `veloscroll_seed`'s `main()` in-process (the backend itself is covered by `test_seed_backend.cpp`):
- euid 0 → rc 1 with the "refusing to run as root" message
- a SeedError from discovery becomes rc 1 + `veloscroll-seed: …` on stderr
- an unknown DE_WM exits before any backend work, listing the supported ones
- unknown flag → exit 2 with "unrecognized arguments"

**`tests/test_docs_links.cpp`** — documentation integrity:
- README + every file in `docs/` and `docs-desktop/` is present
- every relative markdown link resolves to an existing file/directory, and every anchor (same-page or cross-file) matches a heading's GitHub-style slug; code blocks are ignored so example snippets can't false-positive

## Python preset suite

**`tests/test_preset_cli.py`** — `veloscroll_preset.py` as a subprocess against temp config files:
- save writes `presets/<name>.ini` with the key count, is a no-op (no backup) when unchanged, and creates a `.bak-*` on overwrite
- load applies only its group's keys, rewrites lines in place (comments preserved), backs up config.ini, prints per-key `old -> new`, the skipped-keys note and the journalctl hint; other groups' keys are untouched
- a missing preset fails with rc 1 and the exact error; config byte-identical afterwards
- empty-dir message, then a sorted table with the "(absent = not captured)" footer
- empty message, then every backup listed newest first (verified against two real backups)
- default restore puts back the *pre-apply* snapshot of the newest config backup; a bad reference errors with rc 1 and writes nothing
- MAX_BACKUPS is never part of presets: save omits it, a hand-edited preset containing it gets a warn-and-ignore line on every load while its group still applies, and list has no column for it
- with MAX_BACKUPS=0, save-overwrite and change-producing loads apply their changes but write no `.bak-*` files
- argparse-level usage errors and that one failed op stops the rest while earlier ops stay applied

**`tests/test_preset_ops.py`** — the preset CLI's internal machinery:
- value formatting: None→`none`, tuple→hex pair, everything else via str()
- preset names allow letters/digits/`.`/`_`/`-`; paths and spaces are blocked (no traversal out of `presets/`)
- the exact `.bak-<YYYYMMDD-HHMMSSffffff>` backup filename format
- the line-based config rewriter: in-place updates, deterministic append order, section creation, and byte-identical round-trip when nothing changes
- MAX_BACKUPS pruning (incl. -1 = unlimited, 0 = disabled no-op that leaves existing backups untouched, and fail-before-delete on bad values)
- backups are found in both the config dir and `presets/`, newest first
- restore reference resolution (default = newest, ambiguity and path-escape errors)
- the "use loadX to apply these keys" hint groups

## Test helpers (not tests)

- `tests/testutil.h` (C++) — `DaemonTest` fixture (reset the daemon to pure defaults), `waitUntil`, `StdoutCapture`/`StderrCapture` (fd redirect), `ReloadedConfig` (point the daemon at a scenario ini), and the `SimHarness` for the integration tier
- `tests/fakes.h` (C++) — `FakeDev`/`FakeUI`: a fake evdev input device with a recording UInput, plus a queue-backed event source and a pollable file descriptor
- `tests/main.cpp` (C++) — the GoogleTest entry point
- `tests/conftest.py` (Python) — sets `VELOSCROLL_CONFIG` to a nonexistent path **before** importing veloscroll (the import runs the real config load/check/apply block and would otherwise read `/etc/veloscroll/config.ini`); provides the snapshot/restore fixture for daemon globals used by the preset tests
- `pytest.ini`, `requirements-dev.txt` — Python test configuration and dev dependencies

---

Back to the [README](../README.md) · See also: [Advanced](ADVANCED.md), [Configuration](CONFIGURATION.md)
