"""Regression tests for D1: taking over the preview while a map is loading.

Reported: Town10HD preview started, and 0.22 s later a Town01 preview was
posted. The second request destroyed the first session *while its worker sat
inside* ``client.load_world``, and 30.4 s later the new session reported
``state=error`` -- a timeout in the panel with nothing to act on. In another run
the destroy landed before the world name was resolved, so the bare catalogue id
reached the engine and came back as ``Map 'Town01' not found``
(CarlaServer.cpp:451).

Two behaviours are pinned here:

* the world-load slot is reserved process-wide *before* anything is torn down,
  so a second map is refused with a readable 409 and a second click on the map
  that is already loading is answered with that load instead of a rival one;
* the name handed to ``load_world`` is the one the simulator itself listed
  (``Town01_Opt``), never the catalogue id, and a failure to read that list
  raises instead of falling back to a name the engine does not know.

Runs under stdlib unittest (pytest is not installed):

    python -m unittest discover -s tests -v
"""
import unittest
from unittest import mock

from fastapi import HTTPException

from app import session_runner, sessions_api
from app.session_runner import Session, SessionError


class FakeSession:
    """Stand-in for ``Session`` that never touches CARLA."""

    def __init__(self, map_id, state="preview_loading"):
        self.id = "20261202-000000-abcdef"
        self.map_name = map_id
        self.state = state
        self.error = None
        self._load_lease = None
        self.preview_calls = 0

    def adopt_load_lease(self, lease):
        self._load_lease = lease

    def _release_load_lease(self):
        lease = self._load_lease
        if lease is not None:
            self._load_lease = None
            session_runner.world_load_gate.release(lease)

    def destroy(self):
        self._release_load_lease()
        self.state = "stopped"
        return self.status()

    def preview_async(self):
        self.preview_calls += 1
        return self.status()

    def status(self):
        return {"id": self.id, "state": self.state, "map": self.map_name}


class FakeManager:
    def __init__(self):
        self._current = None
        self.created = []

    def current(self):
        return self._current

    @property
    def current_id(self):
        return None if self._current is None else self._current.id

    def create(self, cfg):
        session = FakeSession(cfg.get("map") or "Town01")
        self._current = session
        self.created.append(session)
        return session


def _cfg(map_id):
    return {"map": map_id}


class WorldLoadGateTest(unittest.TestCase):
    def setUp(self):
        session_runner.world_load_gate.reset()
        self.manager = FakeManager()
        self._patches = [
            mock.patch.object(session_runner, "manager", self.manager),
            mock.patch.object(session_runner, "validate_new_session_config",
                              lambda cfg: None),
            mock.patch.object(sessions_api, "session_runner", session_runner),
        ]
        for patch in self._patches:
            patch.start()

    def tearDown(self):
        for patch in reversed(self._patches):
            patch.stop()
        session_runner.world_load_gate.reset()

    def test_reserve_and_release(self):
        lease = session_runner.world_load_gate.reserve("Town01", "test")
        self.assertIsNotNone(lease)
        self.assertIsNone(session_runner.world_load_gate.reserve("Town02", "test"))
        self.assertEqual(session_runner.world_load_gate.holder()["map"], "Town01")
        session_runner.world_load_gate.release(lease)
        self.assertIsNone(session_runner.world_load_gate.holder())

    def test_second_map_while_loading_is_a_readable_409(self):
        first = sessions_api.preview_map(_cfg("Town10HD"))
        self.assertEqual(first["state"], "preview_loading")
        with self.assertRaises(HTTPException) as caught:
            sessions_api.preview_map(_cfg("Town01"))
        self.assertEqual(caught.exception.status_code, 409)
        self.assertIn("正在加载地图 Town10HD", caught.exception.detail)
        self.assertIn("请稍候", caught.exception.detail)
        # The first load was not disturbed: still the current session, still
        # holding the slot, never destroyed.
        self.assertIs(self.manager.current(), self.manager.created[0])
        self.assertEqual(self.manager.current().state, "preview_loading")
        self.assertEqual(len(self.manager.created), 1)

    def test_same_map_while_loading_follows_the_running_load(self):
        first = sessions_api.preview_map(_cfg("Town10HD"))
        second = sessions_api.preview_map(_cfg("Town10HD"))
        self.assertEqual(second["id"], first["id"])
        self.assertTrue(second["duplicate_request"])
        self.assertEqual(len(self.manager.created), 1)
        self.assertEqual(self.manager.created[0].preview_calls, 1)

    def test_slot_is_free_again_when_the_load_finishes(self):
        sessions_api.preview_map(_cfg("Town10HD"))
        self.manager.current()._release_load_lease()
        self.manager.current().state = "preview"
        third = sessions_api.preview_map(_cfg("Town01"))
        self.assertEqual(third["map"], "Town01")
        self.assertEqual(len(self.manager.created), 2)

    def test_create_session_is_refused_while_a_map_loads(self):
        sessions_api.preview_map(_cfg("Town10HD"))
        with self.assertRaises(HTTPException) as caught:
            sessions_api.create_session(_cfg("Town01"))
        self.assertEqual(caught.exception.status_code, 409)
        self.assertIn("正在加载地图", caught.exception.detail)

    def test_a_failure_after_reserving_frees_the_slot(self):
        with mock.patch.object(self.manager, "create", side_effect=RuntimeError("boom")):
            with self.assertRaises(RuntimeError):
                sessions_api.preview_map(_cfg("Town01"))
        self.assertIsNone(session_runner.world_load_gate.holder())

    def test_direct_preview_claims_the_slot_itself(self):
        session = Session.__new__(Session)
        session.state = "created"
        session.config = {"map": "Town01"}
        session.id = "s1"
        session._load_lease = None
        held = session_runner.world_load_gate.reserve("Town10HD", "other")
        self.assertIsNotNone(held)
        with self.assertRaises(SessionError) as caught:
            session.preview()
        self.assertIn("正在加载地图 Town10HD", str(caught.exception))
        session_runner.world_load_gate.release(held)


class FakeMapClient:
    def __init__(self, maps, error=None):
        self.maps = maps
        self.error = error

    def get_available_maps(self):
        if self.error:
            raise RuntimeError(self.error)
        return list(self.maps)


class WorldNameResolutionTest(unittest.TestCase):
    """The engine name from ``get_available_maps``, never the catalogue id."""

    def _session(self, maps, error=None, map_name="Town01"):
        session = Session.__new__(Session)
        session.config = {"map": map_name}
        session.client = FakeMapClient(maps, error)
        return session

    def test_catalogue_id_resolves_to_the_shipped_asset_name(self):
        session = self._session(["Town01_Opt", "Town10HD_Opt"])
        self.assertEqual(session._resolve_world_name(), "Town01_Opt")

    def test_full_paths_are_keyed_the_same_way(self):
        session = self._session(["/Game/Carla/Maps/Town10HD_Opt.Town10HD_Opt"],
                                map_name="Town10HD")
        self.assertEqual(session._resolve_world_name(),
                         "/Game/Carla/Maps/Town10HD_Opt.Town10HD_Opt")

    def test_unreadable_list_raises_instead_of_falling_back(self):
        session = self._session([], error="time-out of 2000ms")
        with self.assertRaises(SessionError) as caught:
            session._resolve_world_name()
        message = str(caught.exception)
        self.assertIn("读不到模拟器的可用地图列表", message)
        # The whole point: the catalogue id must never come back as a map name.
        self.assertNotIn("Town01", message.split("（")[0])

    def test_missing_map_raises_and_lists_what_is_there(self):
        session = self._session(["Town10HD_Opt"])
        with self.assertRaises(SessionError) as caught:
            session._resolve_world_name()
        self.assertIn("Town10HD_Opt", str(caught.exception))

    def test_empty_list_raises(self):
        session = self._session([])
        with self.assertRaises(SessionError):
            session._resolve_world_name()


if __name__ == "__main__":
    unittest.main()
