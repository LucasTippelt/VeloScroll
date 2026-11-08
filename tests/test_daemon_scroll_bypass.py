"""Integration tier: Scroll Bypass latch — DISABLED_BTN repurposed from "swallow this button" to a runtime latch that bypasses velocity scrolling entirely (v2.1.0).

Behavior pinned here: the latch always starts false per daemon start; press edges toggle it and every edge of the bound key is consumed in both states (never reaches the OS); while ON, SCROLL_BTN/SCROLLBTN_H + REL_X/Y + all four wheel codes pass through verbatim with zero velocity output even when motion follows a "held" scroll button; latch-on mid-session drops the session fresh and a still-held-down scroll button does not re-arm on latch-off (the next fresh press starts clean); the state document carries the additive `bypass` field across toggles without changing the values dict shape; hot-reloading DISABLED_BTN while latched clears the latch (rebind or none)."""
import json
import os
import time

from evdev import ecodes as e

from fakes import push, wait_until


BYPASS_INI = "[veloscroll]\nDISABLED_BTN = BTN_TASK\n"


def _latch(v):
    with v.lock:
        return v.scroll_bypass


def _held(v):
    with v.lock:
        return v.held


def _emissions(writes):
    # write() records 3-tuples (EV_REL emits); write_event() passthroughs are 4-tuples — skip those
    return [w for w in writes if len(w) == 3]


# ---------------- latch basics: starts false, press-edge toggle, edges consumed in both states ----------------

def test_latch_starts_false_and_toggles_on_press_edge(sim):
    with sim(BYPASS_INI) as s:
        assert _latch(s.vs) is False               # always starts false per daemon start...
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # press edge latches on...
        wait_until(lambda: _latch(s.vs))
        push(s.dev, e.EV_KEY, e.BTN_TASK, 0)       # release is a no-op while latched (same shape as TOGGLE_SCROLL)...
        time.sleep(0.1)
        assert _latch(s.vs) is True
        push(s.dev, e.EV_KEY, e.BTN_TASK, 2)       # ...and key repeat is too...
        time.sleep(0.1)
        assert _latch(s.vs) is True
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # next press edge latches off again
        wait_until(lambda: not _latch(s.vs))


def test_latched_scroll_buttons_motion_and_wheel_pass_through_verbatim(sim):
    ini = BYPASS_INI + "SCROLL_BTN_H = BTN_EXTRA\n"
    with sim(ini) as s:
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch on...
        wait_until(lambda: _latch(s.vs))
        push(s.dev, e.EV_KEY, e.BTN_SIDE, 1)       # "held" scroll button while bypassed: passes through verbatim...
        push(s.dev, e.EV_REL, e.REL_Y, 480)        # ...motion follows a held scroll button but is never accumulated (no session can be engaged)...
        push(s.dev, e.EV_KEY, e.BTN_EXTRA, 1)      # the H button passes through too...
        push(s.dev, e.EV_REL, e.REL_X, -240)       # ...in both axes...
        for code, val in ((e.REL_WHEEL, 1), (e.REL_WHEEL_HI_RES, -2), (e.REL_HWHEEL, 3), (e.REL_HWHEEL_HI_RES, -4)):
            push(s.dev, e.EV_REL, code, val)       # ...and all four wheel codes flow normally — cursor is never frozen
        time.sleep(0.35)                           # many ticks: zero velocity output while latched...
        assert not _held(s.vs)                     # no session was ever engaged

    writes = list(s.ui.writes)
    assert _emissions(writes) == []                # ...not a single wheel emission (3-tuple)...
    assert writes == [                             # every pushed event passed through verbatim, in order — exact equality; the latch key's own edge is consumed (never reaches the OS), as always
        ("ev", e.EV_KEY, e.BTN_SIDE, 1),
        ("ev", e.EV_REL, e.REL_Y, 480),
        ("ev", e.EV_KEY, e.BTN_EXTRA, 1),
        ("ev", e.EV_REL, e.REL_X, -240),
        ("ev", e.EV_REL, e.REL_WHEEL, 1),
        ("ev", e.EV_REL, e.REL_WHEEL_HI_RES, -2),
        ("ev", e.EV_REL, e.REL_HWHEEL, 3),
        ("ev", e.EV_REL, e.REL_HWHEEL_HI_RES, -4),
    ]


def test_latch_off_restores_hold_to_scroll_on_next_fresh_press(sim):
    with sim(BYPASS_INI) as s:
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch on...
        wait_until(lambda: _latch(s.vs))
        push(s.dev, e.EV_KEY, e.BTN_SIDE, 1)       # ...scroll button passes through while latched (no session)...
        time.sleep(0.05)
        assert not _held(s.vs)
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch off...
        wait_until(lambda: not _latch(s.vs))
        push(s.dev, e.EV_KEY, e.BTN_SIDE, 0)       # the stale release edge is consumed by the (now active) scroll-button block without re-arming anything
        time.sleep(0.05)
        assert not _held(s.vs)

        push(s.dev, e.EV_KEY, e.BTN_SIDE, 1)       # next fresh press starts a clean hold session...
        wait_until(lambda: _held(s.vs))
        push(s.dev, e.EV_REL, e.REL_Y, 480)        # ...and motion scrolls again (velocity output resumes)...
        time.sleep(0.35)

    hi_total = sum(val for t, c, val in _emissions(list(s.ui.writes)) if c == e.REL_WHEEL_HI_RES)
    assert hi_total < 0                            # down-movement scrolls down — normal hold-to-scroll restored


# ---------------- latch-on mid-session drops the session; no re-arm on latch-off ----------------

def test_latch_on_mid_session_drops_it_and_still_held_button_does_not_rearm(sim):
    with sim(BYPASS_INI) as s:
        push(s.dev, e.EV_KEY, e.BTN_SIDE, 1)       # engage a normal hold session...
        wait_until(lambda: _held(s.vs))
        push(s.dev, e.EV_REL, e.REL_Y, 4000)       # full-scale motion -> steady max-rate emission...
        wait_until(lambda: len(_emissions(list(s.ui.writes))) > 0)

        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch on mid-session: drops it fresh (held cleared)...
        wait_until(lambda: not _held(s.vs))
        time.sleep(0.2)                            # a few ticks: once not held the emitter is provably silent (rate/acc zeroed each tick)
        n = len(list(s.ui.writes))

        push(s.dev, e.EV_REL, e.REL_Y, 480)        # scroll button still physically down while latched: motion passes through...
        time.sleep(0.25)                           # ...with zero further velocity output (no session can be engaged)...
        assert not _held(s.vs)

        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch off — the still-held-down scroll button does NOT re-arm (no fresh press edge)...
        wait_until(lambda: not _latch(s.vs))
        push(s.dev, e.EV_REL, e.REL_Y, 480)        # motion stays inert...
        time.sleep(0.25)
        assert not _held(s.vs)

        push(s.dev, e.EV_KEY, e.BTN_SIDE, 0)       # release is consumed without re-arming anything...
        wait_until(lambda: not _held(s.vs))
        n2 = len(list(s.ui.writes))
        time.sleep(0.2)                            # ...and no further wheel output may appear after the session dropped

        assert list(s.ui.writes)[n:] == [          # only the two passthrough motions appeared — no wheel emissions (3-tuples) at all
            ("ev", e.EV_REL, e.REL_Y, 480),
            ("ev", e.EV_REL, e.REL_Y, 480),
        ]

        push(s.dev, e.EV_KEY, e.BTN_SIDE, 1)       # next fresh press starts clean...
        wait_until(lambda: _held(s.vs))
        push(s.dev, e.EV_REL, e.REL_Y, 480)
        time.sleep(0.35)                           # ...and emits again from a fresh origin (sub-full motion -> ramped rate)...

    hi_total = sum(val for t, c, val in _emissions(list(s.ui.writes))[n2:] if c == e.REL_WHEEL_HI_RES)
    assert hi_total < 0                            # down-movement scrolls down — hold-to-scroll fully restored


# ---------------- state document carries the additive `bypass` field ----------------

def _state_env(tmp_path, monkeypatch):
    state = tmp_path / "state"
    # must be set before the sim's module reload re-executes veloscroll.py (module-level STATE_PATH reads it)
    monkeypatch.setenv("VELOSCROLL_STATE_FILE", str(state))
    return str(state)


def _read(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def test_state_document_carries_bypass_field_across_toggles(sim, tmp_path, monkeypatch):
    state = _state_env(tmp_path, monkeypatch)
    ini = BYPASS_INI + "STATE_FILE = true\n"
    with sim(ini) as s:
        wait_until(lambda: os.path.exists(state))
        data = _read(state)
        assert data["bypass"] is False             # idle at startup...
        assert set(data["values"]) == set(s.vs.DAEMON_KEYS)   # values dict shape unchanged — the latch is not a config value
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch on publishes without waiting for a reload...
        wait_until(lambda: _read(state)["bypass"] is True)
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # ...and off again
        wait_until(lambda: _read(state)["bypass"] is False)


# ---------------- hot-reload of DISABLED_BTN while latched clears the latch (B4) ----------------

def test_hot_reload_rebind_while_latched_clears_the_latch(sim, tmp_path, monkeypatch, capsys):
    with sim(BYPASS_INI) as s:                     # DISABLED_BTN = BTN_TASK
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch on...
        wait_until(lambda: _latch(s.vs))
        with open(s.vs.CONFIG_PATH, "w", encoding="utf-8") as f:   # rebind the key mid-latch -> accepted reload clears it (no stuck-on state)...
            f.write("[veloscroll]\nDISABLED_BTN = BTN_EXTRA\n")
        s.vs._maybe_reload_config()                # sim harness has no supervisor thread; drive the same reload directly
        assert _latch(s.vs) is False
        push(s.dev, e.EV_KEY, e.BTN_EXTRA, 1)      # the new binding latches normally from here on...
        wait_until(lambda: _latch(s.vs))

    out = capsys.readouterr().out                  # ...and the level-2 line landed (LOG_LEVEL default is 2)
    assert "bypass latch cleared by button-key change" in out


def test_hot_reload_none_while_latched_unsticks(sim, tmp_path, monkeypatch):
    with sim(BYPASS_INI) as s:                     # DISABLED_BTN = BTN_TASK
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # latch on...
        wait_until(lambda: _latch(s.vs))
        with open(s.vs.CONFIG_PATH, "w", encoding="utf-8") as f:   # set the key to none mid-latch -> un-sticks state (no bypass feature at all)...
            f.write("[veloscroll]\nDISABLED_BTN = none\n")
        s.vs._maybe_reload_config()
        assert _latch(s.vs) is False               # ...the latch clears...
        push(s.dev, e.EV_KEY, e.BTN_TASK, 1)       # the old key is now a plain pass-through button again...
        time.sleep(0.1)
        assert _latch(s.vs) is False

    assert list(s.ui.writes) == [("ev", e.EV_KEY, e.BTN_TASK, 1)]   # ...and its edge reaches the OS verbatim (no feature bound to it anymore)
