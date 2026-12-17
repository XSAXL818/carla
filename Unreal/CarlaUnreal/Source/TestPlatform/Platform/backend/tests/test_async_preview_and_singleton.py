"""Regression tests for async-by-default preview and single-instance backend mutex.

Covers:
1. preview() keeps the CARLA world in asynchronous mode (synchronous_mode=False,
   fixed_delta_seconds=0.0), does not start a background tick thread, and reports
   sync_mode=False in status().
2. start() switches the world to synchronous mode (when run.sync_mode=True) and
   starts the tick loop; stop() / destroy() switches back to asynchronous mode.
3. run._acquire_single_instance_mutex(port) prevents two backend processes from
   starting concurrently on the same port on Windows.
"""
from __future__ import annotations

import ctypes
import sys
import unittest
from pathlib import Path
from unittest import mock

BACKEND_ROOT = Path(__file__).resolve().parents[1]
if str(BACKEND_ROOT) not in sys.path:
    sys.path.insert(0, str(BACKEND_ROOT))

import run as backend_run  # noqa: E402
from app import session_runner  # noqa: E402


class _FakeSettings:
    def __init__(self, synchronous_mode: bool = False, fixed_delta_seconds: float = 0.0):
        self.synchronous_mode = synchronous_mode
        self.fixed_delta_seconds = fixed_delta_seconds
        self.max_substep_delta_time = 0.01
        self.max_substeps = 10


class _FakeTransform:
    class _Loc:
        x = 0.0
        y = 0.0
        z = 0.0

    class _Rot:
        pitch = 0.0
        yaw = 0.0
        roll = 0.0

    def __init__(self):
        self.location = self._Loc()
        self.rotation = self._Rot()


class _FakeMap:
    name = "Carla/Maps/Town10HD_Opt"

    def get_spawn_points(self):
        return [_FakeTransform()]


class _FakeWorld:
    def __init__(self):
        self.settings = _FakeSettings(synchronous_mode=True, fixed_delta_seconds=0.05)
        self.applied: list[tuple[bool, float]] = []
        self.tick_calls = 0

    def get_settings(self):
        return _FakeSettings(self.settings.synchronous_mode, self.settings.fixed_delta_seconds)

    def apply_settings(self, settings):
        self.settings = _FakeSettings(settings.synchronous_mode, settings.fixed_delta_seconds)
        self.applied.append((bool(settings.synchronous_mode), float(settings.fixed_delta_seconds or 0.0)))

    def get_map(self):
        return _FakeMap()

    def set_weather(self, _weather):
        pass

    def tick(self):
        self.tick_calls += 1
        return self.tick_calls


class _FakeTM:
    def __init__(self):
        self.sync_modes: list[bool] = []

    def set_synchronous_mode(self, enabled: bool):
        self.sync_modes.append(bool(enabled))

    def set_random_device_seed(self, _seed: int):
        pass

    def shut_down(self):
        pass


class _FakeClient:
    def __init__(self, world: _FakeWorld, tm: _FakeTM):
        self._world = world
        self._tm = tm

    def set_timeout(self, _t: float):
        pass

    def get_world(self):
        return self._world

    def load_world(self, _name: str):
        return self._world

    def get_trafficmanager(self, _port: int):
        return self._tm

    def start_recorder(self, _path: str, _additional: bool):
        pass

    def stop_recorder(self):
        pass


class _FakeActor:
    type_id = "vehicle.tesla.model3"

    def __init__(self):
        self.autopilot_calls: list[tuple[bool, int]] = []

    def set_autopilot(self, enabled: bool, port: int = 8000):
        self.autopilot_calls.append((bool(enabled), int(port)))

    def get_transform(self):
        return _FakeTransform()

    def destroy(self):
        pass


class AsyncPreviewLifecycleTest(unittest.TestCase):
    def _make_session(self, sync_mode: bool = True):
        cfg = {
            "schema_version": 1,
            "map": "Town10HD",
            "ego": {"blueprint": "vehicle.tesla.model3", "spawn": {"mode": "route_start"}},
            "route": {"source": "preset", "preset_id": "loop"},
            "weather": {"preset": "ClearNoon"},
            "traffic": {"preset": "light", "autopilot": True},
            "algorithm": {"id": "carla.behavior", "params": {}},
            "run": {
                "sync_mode": sync_mode,
                "fixed_delta_seconds": 0.05,
                "record": False,
                "max_duration_s": 120,
            },
        }
        return session_runner.Session("test-async-preview", cfg)

    def test_preview_is_async_and_starts_no_tick_thread(self):
        session = self._make_session()
        world = _FakeWorld()
        tm = _FakeTM()
        client = _FakeClient(world, tm)

        def fake_connect():
            session.client = client
            session.world = world
            session.map = world.get_map()

        with mock.patch.object(session, "_resolve_route", return_value=[]), \
             mock.patch.object(session, "_connect", side_effect=fake_connect), \
             mock.patch.object(session, "_apply_weather"), \
             mock.patch.object(session, "_build_plan", return_value=[]), \
             mock.patch.object(session, "_cache_route_points"), \
             mock.patch.object(session, "_prepare_tm_port"), \
             mock.patch.object(session, "_spawn_ego"), \
             mock.patch.object(session, "_spawn_traffic"), \
             mock.patch.object(session, "_compute_preview_camera"), \
             mock.patch.object(session, "_log_preview_framing"), \
             mock.patch.object(session, "_ego_pose", return_value=None), \
             mock.patch.object(session_runner, "_carla", return_value=mock.MagicMock()):
            st = session.preview()

        self.assertEqual(st["state"], "preview")
        self.assertFalse(st["sync_mode"])
        self.assertIsNone(st["fixed_delta"])
        self.assertFalse(world.settings.synchronous_mode)
        self.assertEqual(world.settings.fixed_delta_seconds, 0.0)
        self.assertIsNone(session._thread)
        self.assertEqual(world.tick_calls, 0)

    def test_start_enables_sync_and_stop_restores_async(self):
        session = self._make_session(sync_mode=True)
        world = _FakeWorld()
        world.settings = _FakeSettings(synchronous_mode=False, fixed_delta_seconds=0.0)
        tm = _FakeTM()
        client = _FakeClient(world, tm)

        session.client = client
        session.world = world
        session.map = world.get_map()
        session.state = "preview"
        session.traffic = [_FakeActor()]
        session._tm_port = 8000

        loop_started = []

        with mock.patch.object(session, "_spawn_walkers"), \
             mock.patch.object(session, "_release_preview_wheel_override"), \
             mock.patch.object(session, "_build_agent", return_value=mock.MagicMock()), \
             mock.patch.object(session, "_start_loop", side_effect=lambda: loop_started.append(True)), \
             mock.patch.object(session, "_ego_pose", return_value=None):
            st = session.start()

        self.assertEqual(st["state"], "running")
        self.assertTrue(st["sync_mode"])
        self.assertAlmostEqual(st["fixed_delta"], 0.05, places=4)
        self.assertTrue(world.settings.synchronous_mode)
        self.assertEqual(tm.sync_modes, [True])
        self.assertEqual(len(loop_started), 1)

        with mock.patch.object(session, "_cleanup_actors"), \
             mock.patch.object(session, "_export"), \
             mock.patch.object(session, "_release_carla"), \
             mock.patch.object(session, "_ego_pose", return_value=None):
            st_stop = session.stop()

        self.assertEqual(st_stop["state"], "stopped")
        self.assertFalse(st_stop["sync_mode"])
        self.assertIsNone(st_stop["fixed_delta"])
        self.assertFalse(world.settings.synchronous_mode)
        self.assertEqual(world.settings.fixed_delta_seconds, 0.0)


@unittest.skipUnless(sys.platform == "win32", "Windows named mutex test")
class SingleInstanceMutexTest(unittest.TestCase):
    def test_second_acquisition_same_port_is_rejected(self):
        test_port = 58765
        first = backend_run._acquire_single_instance_mutex(test_port)
        self.assertTrue(first not in (None, False))
        try:
            second = backend_run._acquire_single_instance_mutex(test_port)
            self.assertIs(second, False)
        finally:
            ctypes.windll.kernel32.CloseHandle(first)

        # Once closed, a new instance can acquire the same port mutex again.
        third = backend_run._acquire_single_instance_mutex(test_port)
        self.assertTrue(third not in (None, False))
        ctypes.windll.kernel32.CloseHandle(third)


class SingletonEgoAndRouteRelocationTest(unittest.TestCase):
    def test_set_route_relocates_singleton_ego_without_respawn_and_sweeps_duplicates(self):
        cfg = {
            "map": "Town10HD",
            "ego": {"blueprint": "vehicle.tesla.model3"},
            "route": {"source": "preset", "preset_id": "loop"},
            "weather": {"preset": "ClearNoon"},
            "traffic": {"preset": "none"},
            "algorithm": {"id": "carla.behavior", "params": {}},
            "run": {"sync_mode": True, "fixed_delta_seconds": 0.05},
        }
        session = session_runner.Session("singleton-ego-test", cfg)

        class _HeroActor:
            def __init__(self, aid, role="hero"):
                self.id = aid
                self.attributes = {"role_name": role}
                self.destroyed = False
                self.transforms = []
                self.controls = []

            def destroy(self):
                self.destroyed = True

            def set_transform(self, tf):
                self.transforms.append(tf)

            def set_target_velocity(self, v):
                pass

            def set_target_angular_velocity(self, v):
                pass

            def apply_control(self, ctrl):
                self.controls.append(ctrl)

            def get_transform(self):
                return self.transforms[-1] if self.transforms else None

        class _ActorList(list):
            def filter(self, _pattern):
                return self

        ego = _HeroActor(101, "hero")
        stray_hero = _HeroActor(202, "hero")
        traffic_car = _HeroActor(303, "autopilot")

        world = _FakeWorld()
        world.get_actors = lambda: _ActorList([ego, stray_hero, traffic_car])
        world.wait_for_tick = lambda _t=1.0: None

        class _Loc:
            def __init__(self, x, y, z):
                self.x, self.y, self.z = x, y, z

        class _Rot:
            def __init__(self, pitch=0.0, yaw=0.0, roll=0.0):
                self.pitch, self.yaw, self.roll = pitch, yaw, roll

        class _Tf:
            def __init__(self, location, rotation):
                self.location = location
                self.rotation = rotation

        class _Wp:
            def __init__(self, x, y, z):
                self.transform = _Tf(_Loc(x, y, z), _Rot(0.0, 90.0, 0.0))
                self.road_id = 12
                self.lane_id = -1
                self.s = 5.0

        fake_carla = mock.MagicMock()
        fake_carla.Location.side_effect = lambda x=0.0, y=0.0, z=0.0: _Loc(x, y, z)
        fake_carla.Rotation.side_effect = lambda pitch=0.0, yaw=0.0, roll=0.0: _Rot(pitch, yaw, roll)
        fake_carla.Transform.side_effect = lambda loc, rot: _Tf(loc, rot)
        fake_carla.Vector3D.side_effect = lambda x=0.0, y=0.0, z=0.0: _Loc(x, y, z)

        session.world = world
        session.map = world.get_map()
        session.state = "preview"
        session.ego = ego

        new_plan = [(_Wp(42.0, -18.0, 0.5), None), (_Wp(42.0, -8.0, 0.5), None)]
        with mock.patch.object(session, "_resolve_route", return_value=[]), \
             mock.patch.object(session, "_build_plan", return_value=new_plan), \
             mock.patch.object(session, "_cache_route_points"), \
             mock.patch.object(session, "request_preview_reframe"), \
             mock.patch.object(session, "_plan_heading_at_start", return_value=90.0), \
             mock.patch.object(session_runner, "_carla", return_value=fake_carla):
            session.set_route(preset_id="arterial")

        # Singleton ego kept its exact actor.id (not destroyed), moved to new route start!
        self.assertIs(session.ego, ego)
        self.assertFalse(ego.destroyed)
        self.assertEqual(len(ego.transforms), 1)
        self.assertAlmostEqual(ego.transforms[0].location.x, 42.0)
        self.assertAlmostEqual(ego.transforms[0].location.y, -18.0)
        self.assertAlmostEqual(ego.transforms[0].rotation.yaw, 90.0)
        # Stray duplicate hero was swept; unrelated traffic car was untouched.
        self.assertTrue(stray_hero.destroyed)
        self.assertFalse(traffic_car.destroyed)


if __name__ == "__main__":
    unittest.main()
