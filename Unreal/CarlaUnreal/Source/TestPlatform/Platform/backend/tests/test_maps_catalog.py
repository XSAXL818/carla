"""Which maps the API admits to having, and which it refuses.

Two defects behind these tests:

* the picker offered exactly the maps in ``paths.ALLOWED_MAPS`` while every
  ``/maps/{map}/*`` route only rejected ``paths.EXCLUDED_MAPS``, so a map that
  was merely commented out of the allow-list (Town01 before this round,
  Town03/Town02/... now) still answered 200 with presets and artwork the UI
  never shows;
* Town01 was dropped from the list to shrink the verification scope and is now
  back, with all four of its presets verified live. The count is asserted here
  so a future "just comment it out" cannot quietly change what ships.

Run with ``python -m unittest discover -s tests`` (pytest is not installed in
the CARLA env).
"""
import unittest

from fastapi.testclient import TestClient

from app import catalog, paths
from app.main import app

# Ids the picker offers, in order. Town01 first, Town10HD second.
EXPECTED_MAPS = ["Town01", "Town10HD"]
# Town01's presets and how many waypoints each one carries (data/routes/Town01.json).
TOWN01_PRESETS = {"loop": 18, "arterial": 36, "cross": 38, "turns": 48}


class MapsCatalogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # No context manager on purpose: that would run the startup handler,
        # which probes CARLA (and starts its watcher) -- these routes must work
        # with the simulator switched off.
        cls.client = TestClient(app)

    def test_the_picker_offers_exactly_two_maps_with_town01_back(self):
        response = self.client.get("/maps")
        self.assertEqual(response.status_code, 200)
        body = response.json()
        self.assertEqual(body["count"], len(EXPECTED_MAPS))
        self.assertEqual([item["id"] for item in body["maps"]], EXPECTED_MAPS)
        self.assertEqual([name for name in paths.ALLOWED_MAPS], EXPECTED_MAPS)

    def test_town01_is_a_full_citizen_of_the_catalogue(self):
        entry = next(item for item in catalog.maps() if item["id"] == "Town01")
        self.assertEqual(sorted(p["id"] for p in entry["presets"]),
                         sorted(TOWN01_PRESETS))
        self.assertGreater(entry["roads"], 0)

    def test_every_town01_preset_serves_its_waypoints(self):
        for preset, waypoints in TOWN01_PRESETS.items():
            with self.subTest(preset=preset):
                response = self.client.get(f"/maps/Town01/routes?preset={preset}")
                self.assertEqual(response.status_code, 200)
                data = response.json()
                chosen = [p for p in data["presets"] if p["id"] == preset][0]
                self.assertEqual(len(chosen["waypoints"]), waypoints)

    def test_a_map_outside_the_allow_list_is_not_served(self):
        # Town03 is the one that looks importable and is not (xodr 369 roads vs
        # 248 in Town03_Opt.umap); Town02 simply is not offered. Both used to
        # answer 200 on every one of these routes.
        for map_name in ("Town03", "Town02", "Town11", "Town15", "no_such_map"):
            for path in ("routes",
                         "thumb.png?w=64&h=48",
                         "preview.svg?width=200&height=120"):
                with self.subTest(map=map_name, path=path):
                    response = self.client.get(f"/maps/{map_name}/{path}")
                    self.assertEqual(response.status_code, 404)

    def test_the_route_rejection_names_the_allow_list(self):
        body = self.client.get("/maps/Town03/routes").json()
        self.assertIn("Town01", body["detail"])
        self.assertIn("Town10HD", body["detail"])

    def test_the_canonical_name_is_accepted_too(self):
        # The panel posts 'Town01_Opt'/'Town01' interchangeably for previews;
        # the path parameter goes through the same resolver as the session API.
        response = self.client.get("/maps/Town01_Opt/routes")
        self.assertEqual(response.status_code, 200)
        self.assertEqual(len(response.json()["presets"]), len(TOWN01_PRESETS))

    def test_town01_card_art_is_rasterised(self):
        response = self.client.get("/maps/Town01/thumb.png?w=272&h=84&preset=loop")
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.headers["content-type"], "image/png")
        self.assertGreater(len(response.content), 1000)


if __name__ == "__main__":
    unittest.main()
