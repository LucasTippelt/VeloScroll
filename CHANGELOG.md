# Changelog

All notable changes to VeloScroll are documented in this file.

## [v2.1.0]
- **Behavior-preserving C++ rewrite of five of the six programs.** The daemon (`veloscroll`) and the four helpers (`veloscroll_seed`, `veloscroll_tuning_helper`, `ListDeviceNames`, `ListButtonPresses`) are now C++ binaries built by CMake, replacing the Python scripts. Behavior is unchanged: same `config.ini` format, parsing/validation semantics, event handling and notch math, log lines (exact strings, levels, order), CLI messages and exit codes, state/distance JSON documents, and `.bak-*` backup mechanics. The **preset (`veloscroll_preset.py`) stays in Python** — it only reads/writes config files and needs no performance rewrite. The state/distance JSON `version` field and the unit `Description` are unchanged (`2.1.0`), so the GUI keeps reading them.
  - **Install/deploy change:** the five binaries install flat to `/usr/lib/veloscroll/` (the `helpers/` subdirectory is gone); the deploy is now `cmake -B build && cmake --build build && sudo cmake --install build` plus copying `veloscroll_preset.py`. The unit's `ExecStart` is now `/usr/lib/veloscroll/veloscroll` (no `python3`).
  - **Tests:** the non-preset pytest suite was ported 1:1 to C++ (GoogleTest, run via `ctest`); the preset tests stay in Python (pytest). CI runs both.
  - **Benchmark:** a dev-only `veloscroll-bench` harness drives the daemon under deterministic workloads; the one-time Python-vs-C++ comparison is captured in [docs/BENCHMARK.md](docs/BENCHMARK.md), and a permanent CI job tracks the C++ daemon against that baseline.
- **Scroll Bypass (`DISABLED_BTN`):** the "swallow a button" no-op is now a latch that bypasses velocity scrolling entirely (vertical + horizontal). A press edge toggles it on/off at runtime — always starts off per daemon start, never persisted; while ON the scroll buttons behave as normal clicks and movement passes through unmediated. Set `none` to disable the feature.
  - The optional GUI renders a red tray icon from the new additive `bypass` field in the state file (requires `STATE_FILE = true`; older GUIs ignore it).
- **Cleanup of `/run/veloscroll`:** stale feed documents (`state`, `distance`) and their orphaned `.tmp-*` crash leftovers are removed at startup and on an accepted hot-reload whenever the corresponding flag is off. Only each feed's exact path and its own tmp pattern in that directory are ever touched — never other files, never the directory itself (systemd `RuntimeDirectory` owns `/run/veloscroll`'s lifecycle).
- Parity with GUI 2.Y.Z (full parity with 2.2.0+, gracefull fallback with earlier versions) Once enough features accumulate or a real parity break occures, Version will be bumped to v3.0.0 and the leftover DISABLED_BTN key will get renamed into SCROLL_BYPASS_BTN which will actually break parity.

### Follow-up (separate repo)

- **GUI repo coupling:** the [VeloScroll GUI](https://github.com/LucasTippelt/VeloScroll-GUI) one-click **Update daemon…** hardcodes the five `.py` deploy paths and the "veloscroll.py changed → restart" trigger, and re-runs the preset/seed/tuning helpers as `python3 <path>`. After this rewrite the GUI update flow breaks for the four programs that became binaries (the preset stays `.py` and keeps working) until the GUI repo is updated to build + deploy the binaries. The state/distance JSON contract is unchanged, so GUI *reading* keeps working.


## [v2.0.0]

Versioning-scheme re-baseline (see VERSIONING.md): X now marks parity breaks with the GUI, Y new features/behavior changes in either component, Z bugfixes and doc updates. The only contract change: the `/run/veloscroll/state` + `/run/veloscroll/distance` documents' `version` field now carries the release version (`2.0.0`) instead of a fixed integer; otherwise unchanged from v1.4.x (copy-deploy model).

## [v1.4.0]

Security hardening + copy-deploy model: **root never executes anything from the checkout.** Everything root-executed now lives in `/usr/lib/veloscroll` (root-owned 755); `/opt/veloscroll` is uniformly user-owned source, updated by git like everything else. New code reaches root only through an explicit deploy — the canonical block in [INSTALL.md](docs/INSTALL.md) or the GUI's one-click Update.

### Changed

#### Copy-deploy model (new install layout)

- Deploy set: `veloscroll.py`, `veloscroll_preset.py`, `helpers/ListDeviceNames.py`, `helpers/ListButtonPresses.py`, `helpers/veloscroll_tuning_helper.py` → `/usr/lib/veloscroll/` (+ `helpers/`), root-owned 755. The block is idempotent and safe to re-run.
- The checkout becomes user-owned (`sudo chown -R $USER:$USER /opt/veloscroll`) — sudo-free `git pull`, uniform source; copy-deploy is load-bearing for the privilege boundary (a pulled change can never reach root on its own).
- All doc commands that run as root now point at `/usr/lib/veloscroll/...` (device discovery, button capture, preset CLI incl. the scoped sudoers rule, tuning helper); per-user `VELOSCROLL_CONFIG` setups are unchanged — nothing elevated runs there.
- `helpers/veloscroll_seed.py` remains user-run in the repo (never elevated) and is not part of the deploy set.

#### systemd unit (`veloscroll.service`)

- `ExecStart` now runs the deployed copy: `/usr/bin/python3 /usr/lib/veloscroll/veloscroll.py`.
- Four new sandbox directives, each test-gated on my machine's distro (KDE Plasma/Wayland): `MemoryDenyWriteExecute=true` (no JIT/W+X mappings), `RestrictNamespaces=true` (the daemon never creates namespaces), `ProtectClock=true` (all timing is monotonic), `ProtectProc=invisible` (the daemon reads nothing from /proc). Existing exclusions (`SystemCallFilter`, `CapabilityBoundingSet`, `PrivateDevices`) stay unset per the unit's rationale, with comments updated to note the copy-deploy boundary.
- Description → `Veloscroll v1.4 - velocity scrolling`.

#### Documentation

- INSTALL.md: new user-owned-checkout step and deploy block (before enabling the unit — otherwise it fails to start); device/button steps run the deployed helpers.
- UPDATING.md: update = sudo-free pull → re-deploy (idempotent) → conditional unit refresh/restart; states explicitly that **the running daemon is always the deployed copy** after checking out any commit/tag; rollback includes the deploy block.
- The per-desktop install guides (KDE Plasma, GNOME, Cinnamon) follow the same chown + deploy steps.

## [v1.3]

This is the first release that includes the optional GUI at https://github.com/LucasTippelt/VeloScroll-GUI. As such, there are a bunch of minor changes to make integration seemless and some minor new features. As always, documentation has been updated.

### Added

#### Core daemon (`veloscroll.py`)

##### Features

- `LEFT_CLICK_RESET`: what releasing `BTN_LEFT` does mid-session — `true` (default) keeps the old behavior, a fresh origin so the next movement scrolls from zero again; `false` keeps the current distance instead, so scrolling continues at its old speed after the click/drag ends. Velocity output is paused while left is down either way.
- `INVERT_H`: horizontal variant of `INVERT` for `SCROLL_BTN_H`; unset or `none` falls back to the vertical value, like every other `_H` key. Lets you invert one axis only (e.g. natural scrolling on the main scroll but not the thumb button).
- New preset example: "Two vertical modes": `SCROLL_BTN` for a slow-to-medium pace and `SCROLL_BTN_H` with `VERTICAL_H = true` for a medium-to-fast pace — e.g. fine reading on the main button, quick page jumps on the thumb button.

##### GUI Integration

- `STATE_FILE`: **False by default, nothing gets written**. When true, the daemon writes a state file, `/run/veloscroll/state`, every 2 seconds. This includes a bunch of things that the GUI then reads, for accurate reporting of all `the DAEMON_KEYS`. Per-machine operational state like `STATE_FILE`, never part of presets. 
- `DISTANCE_FILE`: **False by default, nothing gets written**. when true, the daemon writes a second state file, `/run/veloscroll/distance` — a small JSON document with the live per-axis distances (vertical + horizontal) and the smoothed rate of the active scroll session. It is rewritten on every ticker tick while a button is held (~250 Hz at `TICK = 0.004`) so GUI curve markers move smoothly; one final inactive document goes out when a session ends and nothing is written while idle. Off by default (zero overhead without a consumer); per-machine operational state like `STATE_FILE`, never part of presets. I did A/B performance testing for this and there was no latency/performance impact on my hardware (Ryzen 7 7600X), honestly the writes *should* be cheap, so even on low-end hardware there *should* be only a small performance hit. **Still: it's set to false by default.** 

#### Preset helper (`veloscroll_preset.py`)

- `LEFT_CLICK_RESET` joins the scroll-mode flags: captured by `save` and applied by `loadscroll` / `loadall`.
- New bundled use-case preset [`presets.example/two-vertical.ini`](presets.example/two-vertical.ini): two vertical velocity scrolls on one mouse — Cruising pace on `SCROLL_BTN`, Fast pace with `VERTICAL_H = true` on `SCROLL_BTN_H`; apply with `veloscroll_preset.py loadall two-vertical`.

#### Documentation

- Strongly recommended safety net: the README gains a dedicated section (and INSTALL.md a callout before enabling the service) advising users to set up KDE Connect — or any similar remote-input app — on their phone *before* using VeloScroll, so a misbehaving daemon can be worked around with a Wi-Fi mouse instead of a blind reboot.
- Documented all the other changes.


## [v1.2]

### Added

- Left-button drag-select during a scroll session: while `BTN_LEFT` is held (or latched) alongside an active session, mouse movement and physical wheel events pass through to the virtual cursor so normal click/drag works (e.g. text selection); velocity output pauses while it is down, and releasing left resumes the session from the current position as a fresh origin so there is no rate jump. Always on — no new config key; `BTN_LEFT` keeps its single role if assigned as SCROLL_BTN or DISABLED_BTN.

### Changed

#### systemd integration (`veloscroll.service`)

- Service unit hardened with sandboxing directives: `NoNewPrivileges`, `ProtectSystem=strict` + `ProtectHome`, `PrivateTmp`, kernel tunables/modules/logs and control-group protection, `RestrictSUIDSGID`, `LockPersonality`, `RestrictRealtime`, and `RestrictAddressFamilies=AF_UNIX AF_NETLINK` (no networking at all). Crash-loop start limits added (`StartLimitIntervalSec=60` + `StartLimitBurst=5`: five failures within 60 s move the unit to failed state instead of restarting forever — recover with `systemctl reset-failed veloscroll`). As always, re-copy the updated unit into `/etc/systemd/system/` and run `sudo systemctl daemon-reload`.
  
#### Helper scripts moved to `helpers/`

- All four helper scripts now live in the new `helpers/` directory: `ListButtonPresses.py`, `ListDeviceNames.py`, `veloscroll_seed.py` and `veloscroll_tuning_helper.py`. Only `veloscroll.py` and `veloscroll_preset.py` remain at the repo root. There are no backward-compatibility shims — all paths in docs, comments and tests were updated (e.g. `python3 /opt/veloscroll/helpers/ListDeviceNames.py`, `python3 /opt/veloscroll/helpers/veloscroll_seed.py`).

#### Backup policy: `MAX_BACKUPS` is now a hot-reloaded config.ini key

- `MAX_BACKUPS` moved from a constant in `veloscroll.py` (restart required) to a regular hot-reloaded `config.ini` key; both helper scripts read the live value on every run. Existing configs that don't set it keep the default of 5.
- New semantics: `-1` = unlimited, `N ≥ 1` = keep only the newest N per file family (unchanged), and **new** `0` = backups disabled entirely — no command writes any `.bak-*` files (`veloscroll_preset.py save/load*/restore`, seed or `--remove-stale-config` runs). Existing backups are left untouched and pruning is a no-op for that run. Invalid values: non-integers and anything below -1 (e.g. `-2`).
- Presets never touch the backup policy: `save` does not capture `MAX_BACKUPS`, and no load command (`loadfeel`, `loaddistances`, `loadkeys`, `loaddevice`, `loadscroll`, `loadall`) applies it. A preset file that contains the key (hand-edited) gets a warn-and-ignore line on stderr from every load, and an invalid value there can't fail the load either — it is never applied or validated. `list` no longer shows a column for it.

## [1.1] - 2026-10-30

### Added

#### Core daemon (`veloscroll.py`)

- `OUT_SMOOTH_H`: per-axis rate-follow speed for horizontal velocity scrolling; unset or `none` falls back to the vertical value, like every other `_H` key (the latency model stays vertical-only by design).
- `TOGGLE_SCROLL` / `TOGGLE_SCROLL_H`: per-axis choice of how SCROLL_BTN/SCROLL_BTN_H engages velocity scrolling — hold (default: button must stay pressed) or tap-to-toggle (tap to engage, tap again to disengage; releasing does nothing while toggled). While engaged the axis behaves exactly like a held session (cursor frozen, same ramp from the tap point, clamp at FULL[_H]). `TOGGLE_SCROLL_H` unset or `none` falls back to the vertical value, like every other `_H` key; hot-reloading either key resets any in-progress session instead of leaving a stuck latch.
- `VERTICAL_H`: optional second *vertical* scroll mode for SCROLL_BTN_H — when true, holding the button drives REL_WHEEL/REL_WHEEL_HI_RES from mouse up/down movement using the horizontal ramp values (`*_H` keys), and left/right movement is swallowed (cursor frozen); false (default) keeps today's behavior. `INVERT` flips it like every other axis; hot-reloading it mid-hold resets any in-progress session instead of leaving a stale accumulator behind.
- `MAX_BACKUPS` default changed from -1 (unlimited) to 5, so routine preset loads and seed runs no longer accumulate `.bak-*` backups forever — only the newest 5 per file family are kept. Affects both helper scripts (`veloscroll_preset.py`, `veloscroll_seed.py`); restore unlimited behavior by editing the `MAX_BACKUPS` constant in `veloscroll.py` (restart required, currently you need to set it in `veloscroll.py` with each update).
- Validation: `SCROLL_BTN` and `DISABLED_BTN` must now be different button codes — previously only the SCROLL_BTN_H conflicts were checked, so a shared code silently let scrolling win over the disable.

#### Preset helper (`veloscroll_preset.py`)

- New stdlib-only CLI helper for named presets of the 12 ramp keys: `save <name>` snapshots all 12 into `<config dir>/presets/<name>.ini` (horizontal keys only when explicitly set, so an unset axis keeps its vertical fallback); `loadfeel <name>` applies only the 8 feel keys present in the preset; `loadall <name>` additionally applies the physical distance keys (`DEADZONE_IN`/`FULL_IN` + `_H`) — routine preset swaps can't silently change a user's ramp distances.
- Presets now also carry the 2 scroll-mode flags: presets hold all 14 keys, with `TOGGLE_SCROLL` always captured and `TOGGLE_SCROLL_H` only when explicitly set in config.ini (same rule as every other `_H` key). The flags are loadall-only — `loadfeel` skips them like distance keys, so a feel preset can't silently switch how the button engages scrolling.
- `VERTICAL_H` joins the presets as the 15th key: captured by `save` only when explicitly set in config.ini (same rule as every other `_H` key), and loadall-only with the other scroll-mode flags — `loadfeel` skips it, so a feel preset can't silently switch what SCROLL_BTN_H does.
- Loads are pre-validated with the daemon's own parsing/validation (single source of truth via importing veloscroll), written atomically (temp file + `os.replace`) after a `config.ini.bak-<timestamp>` backup, and backups pruned per `MAX_BACKUPS` — the same knob as `veloscroll_seed.py`. Unknown preset keys are warned about and ignored; no-op loads write nothing.
- Recovery commands: `backups` lists every `.bak-<timestamp>` backup of the config and its presets (newest first); `restore [BACKUP]` puts one back over its original — default is the newest config.ini backup, otherwise any file name as listed or a path relative to the config dir. Restoring the live config passes the same pre-validation gate as a load, and every restore backs up the current state first (so undoing is itself reversible).
- Five bundled presets mirroring TUNING.md in `presets.example/` (balanced, fast, precise, cruising, snappy — the four vertical feel keys each); copy them into `/etc/veloscroll/presets/`.
- `save` now snapshots every daemon key (currently all 25), not just the ramp keys and scroll-mode flags: the button bindings (`SCROLL_BTN`/`SCROLL_BTN_H`/`DISABLED_BTN`) and device selection (`NAME_MATCH`/`DEVICE_MATCH`, incl. `DPI`) are captured too, so a preset can carry a complete machine profile.
- New per-group load commands alongside `loadfeel`: `loaddistances <name>` (the 4 distance keys), `loadkeys <name>` (the 3 button bindings), `loaddevice <name>` (`NAME_MATCH`/`DEVICE_MATCH`/`DPI`) and `loadscroll <name>` (the 3 scroll-mode flags); `loadall <name>` now applies everything present except the key and device groups. A load never touches keys outside its group — skipped keys are listed with the command that would apply them, so partial or older preset files work as-is with every command.
- Multiple operations in one invocation: any number of `COMMAND NAME` pairs (each with its own preset name) run in order, e.g. `veloscroll_preset.py loadfeel fast loaddistances quiet`; a failure stops the rest while earlier operations stay applied and undoable via `restore`.

#### Tuning aid (`veloscroll_tuning_helper.py`)

- New terminal tuning aid for the physical distance keys: with the daemon stopped it exclusively grabs every matching device (full daemon parity) plus a temporary UInput pass-through virtual mouse, and measures real hand movement per hold — in-place distance gauge with the would-be target rate (the daemon's exact ramp formula), a line each time you leave or re-enter the deadzone and each time you cross the full-rate boundary either way, plus a copy-pasteable release summary (elapsed time, peak distance in inches + counts). Movement below/left of the start point is printed negative with a direction label (`(downwards)`/`(upwards)`, `(leftwards)`/`(rightwards)` for horizontal holds without `VERTICAL_H`). No scroll is ever emitted; while held the cursor stays put, between holds the mouse behaves exactly as normal.
- Reads config.ini hot-reloadable like the daemon (1 s poller mirroring `_maybe_reload_config`): a live edit switches the thresholds mid-session (`config reloaded:` per key), a rejected edit keeps the old values; `--config PATH` overrides the config path like every other helper.

#### Device discovery helpers (`ListDeviceNames.py`, `ListButtonPresses.py`)

- Two standalone scripts replacing the inline snippets in the README's "Finding your device name & activation button" section: `ListDeviceNames.py` lists every `/dev/input/event*` node with its name and USB vendor/product ID pair (for reading off `DEVICE_MATCH`/`NAME_MATCH`; unopenable devices are skipped with a note), and `ListButtonPresses.py 30` opens `/dev/input/event30` (a full path works too) and prints every key event as `code value` while you press buttons, so activation button codes can be read off — movement/scroll events are filtered out, Ctrl-C stops cleanly.

#### Documentation

- New Documentation structure: Short, concise README and seperate docs/ folder for Install, Configuration, Presets, Updating and Advanced Guides

## [1.0] - 2026-10-29

Initial release.

### Added

#### Core daemon (`veloscroll.py`)

- Hold-button velocity scrolling: hold a configurable mouse button and moving the mouse scrolls at a speed proportional to distance from the press point; releasing restores normal mouse behavior.
- Compositor-independent operation via `/dev/input` (evdev) + `/dev/uinput`, so behavior is identical under X11, Wayland, and any desktop environment.
- Configurable velocity ramp: `DEADZONE_IN`, `FULL_IN`, `MIN_RATE`, `MAX_RATE`, `CURVE` (ramp shape), `OUT_SMOOTH` (rate smoothing), `TICK` (~250 Hz ticker).
- Optional horizontal velocity scrolling via a second hold button (`SCROLL_BTN_H`), emitting hi-res wheel events, with per-axis overrides (`DEADZONE_IN_H`, `FULL_IN_H`, `MIN_RATE_H`, `MAX_RATE_H`, `CURVE_H`) that fall back to the vertical values.
- `DISABLED_BTN`: optionally swallow a button so it does nothing. Not set by default.
- All other buttons pass through unchanged; the virtual device (`veloscroll-mouse`) advertises every standard mouse button code (0x100–0x11F: `BTN_MISC`/`BTN_0`–`BTN_9` through `BTN_TASK`) for maximum compatability.
- Device selection: `DEVICE_MATCH` (exact USB ID pair or stable path string) with `NAME_MATCH` as case-insensitive substring fallback; supports feeding another tool's virtual device (e.g. input-remapper), but this is currently untested.
- Supervisor loop with hotplug support: a matching device plugged in after startup is picked up within ~2 s, no restart needed; on grab failure the daemon logs `device busy` and keeps retrying until the device frees up.

#### Configuration & logging

- All configuration lives in `/etc/veloscroll/config.ini`, bundled as `config.ini.example`; every key hot-reloads within ~2 s and survives updates (local edits to `veloscroll.py` are not needed or supported).
- Two-layer config: a non-empty config.ini value overrides the built-in default; missing/empty keys fall back to defaults.
- `VELOSCROLL_CONFIG` environment variable override for tests / per-user setups.
- `LOG_LEVEL` 0–3 (errors → events → config detail → debug), hot-reloaded.
- `LATENCY_LOG`: optional per-second measured latency summary (`input p50/p95/max`, tick period, overruns, press→emit, crossing→emit, uinput write) plus a computed latency model line at startup/config change — see README "Latency & debugging".

#### systemd integration (`veloscroll.service`)

- Root system unit for automatic restarts (`Restart=on-failure`), installed to `/etc/systemd/system/`.
- Versioning added to the unit: `Description` now `Veloscroll v1.0 - hold-button velocity scrolling`, so the running unit's version is visible (e.g. via `systemctl status`). When a release changes this file, re-copy it into `/etc/systemd/system/` and run `sudo systemctl daemon-reload`.

#### Pointer-settings seed script (`veloscroll_seed.py`)

- One-shot helper that copies your real mouse's per-device pointer settings into the `veloscroll-mouse` virtual device (KDE Plasma Wayland backend), so it starts out feeling exactly like the real mouse; applies to a running session via KWin's D-Bus interface.
- Options: `--name <NAME>` (select the real mouse by name substring), `--apply-only` (push existing config without re-seeding), `--remove-stale-config` (delete stale `[…][veloscroll-mouse]` groups, writing a `.bak-*` backup first); all modes idempotent.
- Backups of changed `kcminputrc` files with an optional cap via the `MAX_BACKUPS` constant; seed-script constants (`DE_WM`, `VIRTUAL_NAME`, `MAX_BACKUPS`) intentionally kept out of config.ini.

#### Documentation & tuning

- README: TLDR, compatibility/permissions/caveats, dependencies, device & button discovery (with evdev snippets and keycode table), general installation guide, latency model + measured-metrics reference, troubleshooting table, switching mice, hot-reload rules with full key reference, manual update/rollback procedure.
- `TUNING.md`: five ready-to-paste feel presets for the four "feel" keys — Balanced (shipped default), Fast, Precise, Cruising, Snappy.
- Per-desktop guides: KDE Plasma 5/6 (`docs-desktop/kde-plasma.md`), GNOME / Fedora Workstation 44 (`docs-desktop/gnome.md`), Cinnamon (`docs-desktop/cinnamon.md`).
- Hardware notes with verified device IDs and side-button keycodes: Logitech PRO X (G Pro X Superlight) (`docs-hardware/logitech/Logitech_PRO_X.md`).
