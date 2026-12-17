"""Unit tests for POST /sessions/{id}/ego and ego customization payload handling."""
from __future__ import annotations

import sys
from pathlib import Path
from types import SimpleNamespace

BACKEND_DIR = Path(__file__).resolve().parents[1]
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

from app import session_runner  # noqa: E402


class _FakeAttrBP:
    def __init__(self, attrs: set[str]):
        self._attrs = attrs
        self.values: dict[str, str] = {}

    def has_attribute(self, key: str) -> bool:
        return key in self._attrs

    def set_attribute(self, key: str, value: str) -> None:
        self.values[key] = value


def test_apply_ego_blueprint_attrs_sets_color_and_flags():
    bp = _FakeAttrBP({"color", "sticky_control", "terramechanics", "ros2_ackermann_control"})
    session_runner.Session._apply_ego_blueprint_attrs(bp, {
        "color": "24,198,226",
        "attributes": {
            "sticky_control": False,
            "terramechanics": True,
            "ros2_ackermann_control": True,
            "ros2_autoware_control": True,  # absent on bp -> skipped safely
        },
    })
    assert bp.values["color"] == "24,198,226"
    assert bp.values["sticky_control"] == "false"
    assert bp.values["terramechanics"] == "true"
    assert bp.values["ros2_ackermann_control"] == "true"
    assert "ros2_autoware_control" not in bp.values


def test_set_ego_updates_config_in_created_state():
    cfg = {
        "schema_version": 1,
        "map": "Town10HD",
        "ego": {"blueprint": "vehicle.tesla.model3", "spawn": {"mode": "route_start"}},
        "route": {"source": "preset", "preset_id": "loop"},
        "weather": {"preset": "ClearNoon"},
        "traffic": {"preset": "light", "autopilot": True},
        "algorithm": {"id": "carla.behavior", "params": {}},
        "run": {"sync_mode": True, "fixed_delta_seconds": 0.05},
    }
    sess = session_runner.Session("ego-test", cfg)
    custom = {
        "color": "208,28,36",
        "lights": ["LowBeam", "Fog"],
        "doors": ["FL"],
        "preview_steer_deg": 18.0,
        "physics": {"mass": 1400.0, "max_torque": 620.0, "abs_enabled": True},
    }
    status = sess.set_ego("vehicle.ue4.audi.tt", custom)
    assert status["id"] == "ego-test"
    assert sess.config["ego"]["blueprint"] == "vehicle.ue4.audi.tt"
    assert sess.config["ego"]["custom"]["color"] == "208,28,36"
    assert sess.config["ego"]["custom"]["lights"] == ["LowBeam", "Fog"]
    assert sess.config["ego"]["custom"]["physics"]["mass"] == 1400.0


def test_capture_ego_bbox_populates_ego_pose():
    cfg = {
        "schema_version": 1,
        "map": "Town10HD",
        "ego": {"blueprint": "vehicle.firetruck.actors", "spawn": {"mode": "route_start"}},
        "route": {"source": "preset", "preset_id": "loop"},
        "weather": {"preset": "ClearNoon"},
        "traffic": {"preset": "light", "autopilot": True},
        "algorithm": {"id": "carla.behavior", "params": {}},
        "run": {"sync_mode": True, "fixed_delta_seconds": 0.05},
    }
    sess = session_runner.Session("ego-bbox-test", cfg)
    sess.ego = SimpleNamespace(
        bounding_box=SimpleNamespace(
            extent=SimpleNamespace(x=4.5, y=1.35, z=1.65),
            location=SimpleNamespace(x=0.0, y=0.0, z=1.65),
        ),
        get_transform=lambda: SimpleNamespace(
            location=SimpleNamespace(x=10.0, y=20.0, z=0.3),
            rotation=SimpleNamespace(yaw=90.0),
        ),
        get_velocity=lambda: SimpleNamespace(x=0.0, y=0.0, z=0.0),
        get_control=lambda: SimpleNamespace(throttle=0.0, brake=0.0, steer=0.0, hand_brake=False, gear=0),
    )
    pose = sess._ego_pose()
    assert pose is not None
    assert pose["bbox"] == {"ex": 4.5, "ey": 1.35, "ez": 1.65, "cz": 1.65}
