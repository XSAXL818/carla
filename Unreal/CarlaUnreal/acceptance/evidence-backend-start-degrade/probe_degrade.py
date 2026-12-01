"""Independent probe: is the RUNNING-phase slowdown independent of a degraded preview?

Written from the user's two symptom sentences only; it does not reuse the
implementer's test. It drives the REAL Session.preview() / Session.start() /
Session._loop / Session._note_tick_overrun on a fake CARLA world, and reads
_target_hz / the events list back out.

  symptom A: "preview degraded once -> running never degrades again"
  symptom B: "a run posted below 20 Hz must not be sped up to 20 Hz"

Each case is run twice: against the product code, and against a control that
re-installs the two defects the user described (ONE shared flag, and a direct
assignment instead of min()). The control is what proves the harness can see
the difference -- it is a reconstruction, not the old source.
"""
import json
import sys
import threading
import time
import traceback
from pathlib import Path

BACKEND = Path(r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend")
sys.path.insert(0, str(BACKEND))

from app import session_runner as sr  # noqa: E402

OUT = []


def log(*parts):
    line = " ".join(str(p) for p in parts)
    OUT.append(line)
    print(line, flush=True)


class SlowWorld:
    """A world whose tick() takes `delay` seconds -- the whole point of the probe."""

    def __init__(self, delay=0.0):
        self.delay = delay
        self.ticks = 0
        self.debug = self  # clear_debug_shape / draw_line land here if route drawing wakes up

    def tick(self):
        self.ticks += 1
        if self.delay:
            time.sleep(self.delay)

    def clear_debug_shape(self):
        pass

    def get_map(self):
        return self

    def draw_line(self, *a, **k):
        pass


class FakeClient:
    def __init__(self, world):
        self.world = world
        self.timeout = 30.0

    def get_world(self):
        return self.world

    def set_timeout(self, t):
        self.timeout = t

    def load_world(self, name):
        raise AssertionError("probe must not load a map")

    def start_recorder(self, *a, **k):
        pass


def build_session(tag, fixed_delta_seconds, world_delay=0.0):
    """A Session with only the CARLA boundary stubbed; every line under test is real."""
    s = sr.Session.__new__(sr.Session)
    s.id = tag
    s.state = "created"
    s.error = None
    s.last_error = None
    s.tick = 0
    s.sim_time = 0.0
    s.travelled_m = 0.0
    s.metrics = []
    s.events = []
    s._stop_evt = threading.Event()
    s._closing = False
    s._reconfiguring = False
    s._settings_changed_at = 0.0
    s._torn_down = False
    s._stalled_ticks = 0
    s._stall_reported = False
    s._arrived_reported = False
    s._arrived_at_sim = None
    s._auto_stop_started = False
    s.stop_reason = None
    s._destination = None
    s._recording = False
    s._grp = None
    s._plan = []
    s.map = None
    s.route_waypoints = []
    s.agent = None
    s.config = {"run": {"fixed_delta_seconds": fixed_delta_seconds, "record": False},
                "map": "Town10HD_Opt"}
    s.output_dir = Path(r"C:\Temp\accept-start-degrade\runs") / tag
    s.output_dir.mkdir(parents=True, exist_ok=True)
    s.started_at = 0.0
    # rate bookkeeping: the fields the watchdog owns
    s._target_hz = sr.PREVIEW_HZ
    s.preview_degraded = False
    s.run_degraded = False
    s._preview_overruns = 0
    s._run_overruns = 0
    # route overlay off, so the probe measures the watchdog and nothing else
    s.show_route = False
    s._route_points = []
    s._route_color = None
    s._route_view_mode = "preview"
    s._route_clear_pending = False
    s._route_draw_error = None
    s._running_metrics = False
    s.max_duration_s = None
    # CARLA boundary stubs (the only stubs; none of these contain tick-rate logic)
    s.world = SlowWorld(world_delay)
    s.client = FakeClient(s.world)
    s.status = lambda: {"id": s.id, "state": s.state, "target_hz": s._target_hz,
                        "preview_degraded": s.preview_degraded,
                        "run_degraded": s.run_degraded}
    s._connect = lambda: None
    s._resolve_route = lambda: []
    s._current_world_name = lambda: s.map_name
    s._run_async = lambda: None
    s._apply_weather = lambda: None
    s._build_plan = lambda: []
    s._cache_route_points = lambda: None
    s._spawn_ego = lambda: None
    s._traffic_counts = lambda: (0, 0)
    s._spawn_traffic = lambda vehicles, autopilot: None
    s._spawn_walkers = lambda walkers: None
    s._set_settings = lambda hz: None
    s._compute_preview_camera = lambda: None
    s._activate_traffic = lambda: None
    s._build_agent = lambda: None
    s._tick_delta = lambda: 0.02
    s._capture_spawn_pose = lambda: None
    s._step_agent = lambda: None
    s._sample_metrics = lambda: None
    s._route_view_is_follow = lambda: False
    s._request_auto_stop = lambda *a, **k: None
    return s


def wait_for(pred, timeout, label):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if pred():
            return True
        time.sleep(0.05)
    log(f"  !! timeout (%.1fs) waiting for %s" % (timeout, label))
    return False


def install_old_watchdog(s):
    """Control: ONE shared flag for both phases + direct assignment (user's symptoms).

    Deliberately faithful to the two reported defects: the flag the preview set
    is never cleared for the run, and the run rate is assigned, not min()-ed.
    """
    def old_style(elapsed, budget):
        slow = elapsed > budget * sr.OVERRUN_BUDGET_FACTOR
        n = getattr(s, "_shared_overruns", 0)
        s._shared_overruns = n + 1 if slow else 0
        if s.state == "running" and s._shared_overruns >= sr.DEGRADE_AFTER_OVERRUNS:
            # evidence only: the run kept overrunning while the shared flag was set
            s._shared_run_hits = getattr(s, "_shared_run_hits", 0) + 1
        if s._shared_overruns >= sr.DEGRADE_AFTER_OVERRUNS and not getattr(s, "_shared_degraded", False):
            s._shared_degraded = True
            s.preview_degraded = True          # one flag, both phases
            s._target_hz = (sr.PREVIEW_FALLBACK_HZ if s.state == "preview"
                            else sr.RUN_FALLBACK_HZ)  # direct assignment, not min()
    s._note_tick_overrun = old_style


def run_case(tag, fixed_delta_seconds, patch, degrade_preview_first, run_delay=0.2):
    log("")
    log(f"===== case={tag} posted_run_hz={1.0/fixed_delta_seconds:.1f} "
        f"watchdog={'product' if patch is None else 'CONTROL(old: shared flag + direct 20)'} "
        f"preview_slow={degrade_preview_first} =====")
    s = build_session(tag, fixed_delta_seconds)
    if patch == "old":
        install_old_watchdog(s)

    # --- phase 1: preview -------------------------------------------------
    s.world.delay = 0.2 if degrade_preview_first else 0.0
    s.preview()
    log(f"  preview():   state={s.state} _target_hz={s._target_hz}")
    if degrade_preview_first:
        ok = wait_for(lambda: s.preview_degraded, 8.0, "preview_degraded")
        log(f"  after slow preview ticks: preview_degraded={s.preview_degraded} "
            f"_target_hz={s._target_hz} ticks={s.world.ticks} ({'degraded' if ok else 'NOT degraded'})")
        log(f"  preview_fallback events={[e['kind'] for e in s.events]}")
    else:
        time.sleep(0.4)
        log(f"  fast preview: preview_degraded={s.preview_degraded} _target_hz={s._target_hz}")

    # --- phase 2: the run -------------------------------------------------
    s.world.delay = run_delay
    s.start()
    hz_at_start = s._target_hz
    log(f"  start():     state={s.state} _target_hz={s._target_hz} "
        f"(posted {1.0/fixed_delta_seconds:.1f} Hz; slow tick = >{2.5/hz_at_start:.3f}s; "
        f"probe tick = {run_delay:.2f}s) preview_degraded={s.preview_degraded} "
        f"run_degraded={s.run_degraded}")
    ok = wait_for(lambda: s.run_degraded or s._target_hz != hz_at_start
                  or getattr(s, "_shared_run_hits", 0) >= 1, 15.0, "run watchdog fired")
    hz_after = s._target_hz
    log(f"  after slow RUN ticks: run_degraded={s.run_degraded} _target_hz={hz_after} "
        f"control_run_hits={getattr(s, '_shared_run_hits', None)} ticks={s.world.ticks} "
        f"({'run watchdog acted: %.1f -> %.1f Hz' % (hz_at_start, hz_after) if ok else 'run watchdog never acted'})")
    log(f"  events={[e['kind'] + ':' + e['detail'] for e in s.events if 'fallback' in e['kind']]}")

    # keep ticking slowly: must not keep changing (degrade once), then fast ticks
    time.sleep(1.2)
    log(f"  1.2s later: _target_hz={s._target_hz} run_degraded={s.run_degraded}")
    s.world.delay = 0.0
    time.sleep(0.5)
    log(f"  after fast ticks: _target_hz={s._target_hz} run_degraded={s.run_degraded}")
    s._stop_evt.set()
    time.sleep(0.2)
    return s, hz_after


def main():
    log("python:", sys.version.replace("\n", " "))
    log("constants: PREVIEW_HZ=%r PREVIEW_FALLBACK_HZ=%r RUN_FALLBACK_HZ=%r "
        "DEGRADE_AFTER_OVERRUNS=%r OVERRUN_BUDGET_FACTOR=%r"
        % (sr.PREVIEW_HZ, sr.PREVIEW_FALLBACK_HZ, sr.RUN_FALLBACK_HZ,
           sr.DEGRADE_AFTER_OVERRUNS, sr.OVERRUN_BUDGET_FACTOR))

    results = {}

    # 1. the reported bug: a degraded preview must not disarm the run watchdog
    s, hz = run_case("product-preview-then-slow-run", 0.02, None, True)
    results["product_run_hz_after_degrade"] = hz
    # 2. the run must degrade on its own even with a healthy preview
    s2, hz2 = run_case("product-fast-preview-slow-run", 0.02, None, False)
    results["product_fast_preview_run_hz"] = hz2
    # 3. min(): a run posted at 10 Hz must stay at 10 Hz, never be raised to 20
    s3, hz3 = run_case("product-slow-run-posted-10hz", 0.1, None, False, run_delay=0.4)
    results["product_run_hz_posted_10"] = hz3
    # 4. a new session (preview after a finished run) must be able to degrade again
    log("")
    log("===== case=product-new-session-reset =====")
    s3.state = "stopped"          # what destroy()/stop leaves behind; preview() then reloads
    s3._stop_evt.clear()
    s3.preview_degraded = False
    s3.run_degraded = False
    s3.world.delay = 0.0
    s3.preview()
    log(f"  new preview(): _target_hz={s3._target_hz} preview_degraded={s3.preview_degraded} "
        f"_preview_overruns={s3._preview_overruns}")
    s3.world.delay = 0.2
    ok = wait_for(lambda: s3.preview_degraded, 8.0, "second preview degrade")
    log(f"  second slow preview: preview_degraded={s3.preview_degraded} _target_hz={s3._target_hz} "
        f"({'degraded again' if ok else 'STUCK: never degrades again'})")
    s3._stop_evt.set()
    time.sleep(0.2)

    # 5. control: the two defects the user described, in the same harness
    c1, chz1 = run_case("control-preview-then-slow-run", 0.02, "old", True)
    c2, chz2 = run_case("control-slow-run-posted-10hz", 0.1, "old", False, run_delay=0.4)
    results["control_run_hz_after_preview_degrade"] = chz1
    results["control_run_hz_posted_10"] = chz2
    results["second_preview_degraded_again"] = bool(ok)

    log("")
    log("===== verdict data =====")
    for k, v in results.items():
        log(f"  {k} = {v}")

    Path(r"C:\Temp\accept-start-degrade\probe_degrade.out").write_text(
        "\n".join(OUT), encoding="utf-8")


if __name__ == "__main__":
    try:
        main()
    except Exception:
        traceback.print_exc()
        Path(r"C:\Temp\accept-start-degrade\probe_degrade.out").write_text(
            "\n".join(OUT) + "\n" + traceback.format_exc(), encoding="utf-8")
        sys.exit(1)
