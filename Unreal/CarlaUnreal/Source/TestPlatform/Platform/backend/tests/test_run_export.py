"""What ``runs/<id>/config.json`` says about the delta a run actually used.

A run that overran its tick budget is re-applied at a coarser fixed delta
(30 Hz -> 20 Hz, 0.03333 s -> 0.05 s), so the exported config must not leave a
reader believing the request is what ran. A preview's fallback is different:
it only lengthens the tick interval, never the world step, and must never be
recorded as a run degradation.

Run with ``python -m unittest discover -s tests`` (pytest is not installed in
the CARLA env).
"""
import json
import tempfile
import unittest
from pathlib import Path

from app.session_runner import RUN_FALLBACK_HZ, Session


def _export_session(output_dir, *, state="running", requested=0.03333,
                    target_hz=30.0, run_degraded=False, started=True):
    """A Session with only the fields ``_export`` touches."""
    session = Session.__new__(Session)
    session.output_dir = output_dir
    session.config = {"map": "Town10HD",
                      "run": {"fixed_delta_seconds": requested,
                              "max_duration_s": 300}}
    session.route_waypoints = []
    session.metrics = []
    session.events = []
    session.id = "test-session"
    session.state = state
    session.sim_time = 1.5
    session.tick = 45
    session.sync_lost = False
    session.stop_reason = "user"
    session.max_duration_s = 300.0
    session.created_at = 100.0
    session.started_at = 101.0 if started else None
    session.stopped_at = 110.0
    session.run_degraded = run_degraded
    session.preview_degraded = False
    session._target_hz = target_hz
    return session


class EffectiveDeltaExportTest(unittest.TestCase):
    def _export(self, **kwargs):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        out = Path(tmp.name)
        session = _export_session(out, **kwargs)
        session._export()
        config = json.loads((out / "config.json").read_text(encoding="utf-8"))
        summary = json.loads((out / "summary.json").read_text(encoding="utf-8"))
        return config, summary

    def test_a_degraded_run_exports_the_delta_it_actually_stepped_at(self):
        config, summary = self._export(
            requested=0.03333, target_hz=RUN_FALLBACK_HZ, run_degraded=True)

        # The request keeps its meaning and its name; the effective pair sits
        # beside it instead of rewriting it.
        self.assertEqual(config["run"]["fixed_delta_seconds"], 0.03333)
        self.assertAlmostEqual(config["effective_fixed_delta_seconds"], 0.05,
                               places=5)
        self.assertIs(config["degraded"], True)
        # summary.json carries the same pair, so a summary read alone cannot
        # mistake the degraded run for the requested pace.
        self.assertEqual(summary["fixed_delta_seconds"], 0.03333)
        self.assertAlmostEqual(summary["effective_fixed_delta_seconds"], 0.05,
                               places=5)
        self.assertIs(summary["degraded"], True)

    def test_a_run_that_never_degraded_exports_the_request_as_effective(self):
        config, summary = self._export(
            requested=0.03333, target_hz=30.0, run_degraded=False)

        self.assertEqual(config["effective_fixed_delta_seconds"], 0.03333)
        self.assertIs(config["degraded"], False)
        self.assertEqual(summary["effective_fixed_delta_seconds"], 0.03333)
        self.assertIs(summary["degraded"], False)

    def test_a_degraded_preview_is_not_a_degraded_run(self):
        # A preview that fell back to 0.5 Hz still steps at 0.03333 s; only its
        # tick interval grew. It must not be recorded as a run degradation.
        config, summary = self._export(
            state="preview", requested=0.03333, target_hz=0.5,
            run_degraded=False, started=False)

        self.assertEqual(config["effective_fixed_delta_seconds"], 0.03333)
        self.assertIs(config["degraded"], False)
        self.assertEqual(summary["effective_fixed_delta_seconds"], 0.03333)
        self.assertIs(summary["degraded"], False)


if __name__ == "__main__":
    unittest.main()
