# Acceptance probe 24d: try to hit the original "first plan fails, 47 hops failed"
# window with the preset that has 47 hops (turns / cross = 48 waypoints), cold.
import json, os, sys, time
import carla

ROUTES = r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\data\routes\Town10HD.json"


def waypoints(preset):
    with open(ROUTES, "r", encoding="utf-8") as f:
        data = json.load(f)
    for entry in data["presets"]:
        if entry.get("id") == preset:
            return entry["waypoints"]
    raise KeyError(preset)


def resolve(m, wps):
    t0 = time.perf_counter()
    bad = []
    for wp in wps:
        got = m.get_waypoint_xodr(int(wp["road_id"]), int(wp.get("lane_id", -1)), float(wp["s"]))
        if got is None:
            bad.append(wp)
    return len(wps) - len(bad), len(wps), bad, time.perf_counter() - t0


def main():
    c = carla.Client("127.0.0.1", 2000)
    c.set_timeout(120.0)
    for preset in ("turns", "cross", "arterial"):
        try:
            wps = waypoints(preset)
        except Exception as exc:  # noqa: BLE001
            print(f"{preset}: cannot read preset ({exc})")
            continue
        t0 = time.perf_counter()
        w = c.load_world("Town10HD_Opt")
        load_s = time.perf_counter() - t0
        m = w.get_map()                      # exactly what the pre-fix code did first
        roads = len(m.get_topology())
        ok, total, bad, res_s = resolve(m, wps)
        print(f"{preset}: load_world {load_s:.2f}s | topology {roads} roads | "
              f"resolved {ok}/{total} in {res_s*1000:.1f} ms | unresolved {len(bad)}")
        if bad:
            print("   first unresolved:", bad[0])


if __name__ == "__main__":
    main()

