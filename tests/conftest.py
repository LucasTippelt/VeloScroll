"""Shared fixtures for the VeloScroll preset test suite.

VELOSCROLL_CONFIG must point at a *nonexistent* path before veloscroll is first
imported: `import veloscroll` runs load_config()/check_config()/apply_values() and
calls sys.exit(1) on a broken config (veloscroll.py startup block). A missing file
yields pure code defaults, which every tier expects as the baseline state.

All fixtures restore every daemon global afterwards — the module is deliberately
global-heavy (30 config keys + derived counts + held-state), and tests must never
leak state into each other.
"""
import importlib
import os
import sys
import tempfile

import pytest

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS_DIR = os.path.dirname(os.path.abspath(__file__))
for _p in (REPO_ROOT, TESTS_DIR):
    if _p not in sys.path:
        sys.path.insert(0, _p)

# unique per process so parallel test runs never share (or clobber) a config path
_DEFAULT_CONFIG_ENV = os.path.join(tempfile.gettempdir(), f"veloscroll-pytest-{os.getpid()}.ini")
assert not os.path.exists(_DEFAULT_CONFIG_ENV), "expected the default test config path to be absent"
os.environ.setdefault("VELOSCROLL_CONFIG", _DEFAULT_CONFIG_ENV)

# same guard for the state file (STATE_FILE = True): any accidental write lands in /tmp, never /run/veloscroll
_DEFAULT_STATE_ENV = os.path.join(tempfile.gettempdir(), f"veloscroll-pytest-{os.getpid()}-state")
assert not os.path.exists(_DEFAULT_STATE_ENV), "expected the default test state path to be absent"
os.environ.setdefault("VELOSCROLL_STATE_FILE", _DEFAULT_STATE_ENV)

# same guard for the distance file (DISTANCE_FILE = True)
_DEFAULT_DISTANCE_ENV = os.path.join(tempfile.gettempdir(), f"veloscroll-pytest-{os.getpid()}-distance")
assert not os.path.exists(_DEFAULT_DISTANCE_ENV), "expected the default test distance path to be absent"
os.environ.setdefault("VELOSCROLL_DISTANCE_FILE", _DEFAULT_DISTANCE_ENV)


# runtime globals that must be restored after every test (see veloscroll.py module state)
_STATE_KEYS = (
    "DEADZONE", "FULL", "DEADZONE_H", "FULL_H",
    "held", "held_v", "held_h", "mode", "offset", "h_offset", "acc_notch", "ticker_reset", "btn_left_down",
    "scroll_bypass",   # runtime latch (never persisted): a latched test must never leak into the next one
    "_cfg_stat", "_cfg_load_info",
    "CONFIG_PATH",   # parse tests point it at tmp files; a leaked path must never outlive its test
    "_state_writing",   # main() flips this on; unit tests must start from the fresh-import value
    "_smooth_rate", "_dist_held_published",   # ticker-owned distance-feed state: a held session in one test must not leak into the next
)


@pytest.fixture(scope="session")
def veloscroll_module():
    """Import veloscroll once for the whole session (the env guard above makes this safe)."""
    return importlib.import_module("veloscroll")


@pytest.fixture
def vs(veloscroll_module):
    """The live veloscroll module, with every daemon global snapshotted and restored around the test."""
    v = veloscroll_module
    keys = tuple(v.DAEMON_KEYS) + _STATE_KEYS
    snapshot = {k: getattr(v, k) for k in keys}
    dict_snapshots = {n: dict(getattr(v, n)) for n in ("active", "devices", "last_fail_log", "_read_stop", "_release_ts")}
    yield v
    for key, val in snapshot.items():
        setattr(v, key, val)
    for name, saved in dict_snapshots.items():
        cur = getattr(v, name)
        cur.clear()
        cur.update(saved)
    v._lat_reset_windows()
    v._lat_reset_hold()
