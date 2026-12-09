"""Tests for B12a: carla_bridge._probe() reuses _client and self-heals on failure."""
import unittest
from unittest import mock

from app import carla_bridge, paths


class _FakeClient:
    def __init__(self, *, fail_world=False, fail_version=False):
        self.fail_world = fail_world
        self.fail_version = fail_version
        self.timeouts = []
        self.world_calls = 0

    def set_timeout(self, timeout):
        self.timeouts.append(timeout)

    def get_client_version(self):
        return "1.0"

    def get_server_version(self):
        if self.fail_version:
            raise RuntimeError("server handshake failed")
        return "1.0-test"

    def get_world(self):
        self.world_calls += 1
        if self.fail_world:
            raise RuntimeError("world stream lost")
        return object()


class ProbeClientReuseTest(unittest.TestCase):
    def setUp(self):
        self._saved = (
            carla_bridge._client,
            carla_bridge._client_target,
            carla_bridge._client_created_count,
            carla_bridge._client_reused_count,
            paths.CARLA_HOST,
            paths.CARLA_PORT,
        )
        carla_bridge._client = None
        carla_bridge._client_target = None
        carla_bridge._client_created_count = 0
        carla_bridge._client_reused_count = 0

    def tearDown(self):
        (
            carla_bridge._client,
            carla_bridge._client_target,
            carla_bridge._client_created_count,
            carla_bridge._client_reused_count,
            paths.CARLA_HOST,
            paths.CARLA_PORT,
        ) = self._saved

    def test_healthy_probes_reuse_single_client(self):
        created = []

        def fake_make(host, port, timeout=None):
            cli = _FakeClient()
            cli.set_timeout(timeout)
            created.append(cli)
            return cli

        with mock.patch.object(carla_bridge, "carla", object()), \
             mock.patch.object(carla_bridge, "port_open", return_value=True), \
             mock.patch.object(carla_bridge, "make_client", side_effect=fake_make) as mk:
            r1 = carla_bridge._probe()
            r2 = carla_bridge._probe()

        self.assertTrue(r1["connected"])
        self.assertTrue(r2["connected"])
        self.assertEqual(mk.call_count, 1)
        self.assertEqual(len(created), 1)
        self.assertEqual(created[0].world_calls, 2)
        self.assertEqual(carla_bridge._client_created_count, 1)
        self.assertEqual(carla_bridge._client_reused_count, 1)
        self.assertIs(carla_bridge._client, created[0])

    def test_stale_client_is_cleared_and_rebuilt_on_failure(self):
        first = _FakeClient()
        second = _FakeClient()
        seq = iter([first, second])

        with mock.patch.object(carla_bridge, "carla", object()), \
             mock.patch.object(carla_bridge, "port_open", return_value=True), \
             mock.patch.object(carla_bridge, "make_client", side_effect=lambda *a, **kw: next(seq)) as mk:
            r1 = carla_bridge._probe()
            self.assertTrue(r1["connected"])
            first.fail_world = True
            r2 = carla_bridge._probe()

        self.assertTrue(r2["connected"])
        self.assertEqual(mk.call_count, 2)
        self.assertIs(carla_bridge._client, second)
        self.assertEqual(carla_bridge._client_created_count, 2)
        self.assertEqual(carla_bridge._client_reused_count, 0)

    def test_both_cached_and_rebuilt_fail_clears_client_then_recovers(self):
        first = _FakeClient()
        broken = _FakeClient(fail_world=True)
        recovered = _FakeClient()
        seq = iter([first, broken, recovered])

        with mock.patch.object(carla_bridge, "carla", object()), \
             mock.patch.object(carla_bridge, "port_open", return_value=True), \
             mock.patch.object(carla_bridge, "make_client", side_effect=lambda *a, **kw: next(seq)):
            self.assertTrue(carla_bridge._probe()["connected"])
            first.fail_world = True
            failed = carla_bridge._probe()
            self.assertFalse(failed["connected"])
            self.assertIsNone(carla_bridge._client)
            healed = carla_bridge._probe()
            self.assertTrue(healed["connected"])
            self.assertIs(carla_bridge._client, recovered)

    def test_closed_port_clears_cached_client_without_make_client(self):
        carla_bridge._client = _FakeClient()
        carla_bridge._client_target = (paths.CARLA_HOST, paths.CARLA_PORT)

        with mock.patch.object(carla_bridge, "carla", object()), \
             mock.patch.object(carla_bridge, "port_open", return_value=False), \
             mock.patch.object(carla_bridge, "make_client") as mk:
            res = carla_bridge._probe()

        self.assertFalse(res["connected"])
        self.assertFalse(res["port_open"])
        self.assertIsNone(carla_bridge._client)
        self.assertIsNone(carla_bridge._client_target)
        mk.assert_not_called()

    def test_endpoint_change_does_not_reuse_previous_client(self):
        c1 = _FakeClient()
        c2 = _FakeClient()
        seq = iter([c1, c2])

        with mock.patch.object(carla_bridge, "carla", object()), \
             mock.patch.object(carla_bridge, "port_open", return_value=True), \
             mock.patch.object(carla_bridge, "make_client", side_effect=lambda *a, **kw: next(seq)) as mk:
            self.assertTrue(carla_bridge._probe()["connected"])
            paths.CARLA_PORT = paths.CARLA_PORT + 1
            self.assertTrue(carla_bridge._probe()["connected"])

        self.assertEqual(mk.call_count, 2)
        self.assertIs(carla_bridge._client, c2)
        self.assertEqual(carla_bridge._client_target, (paths.CARLA_HOST, paths.CARLA_PORT))


if __name__ == "__main__":
    unittest.main()
