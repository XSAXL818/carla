#!/usr/bin/env python

"""Drive an ego vehicle along a fixed OpenDRIVE waypoint route.

Only the CARLA Python API and the Python standard library are used. The route
is derived from map waypoints, so the same start/end spawn points produce the
same path. Optional NPC traffic still uses CARLA Traffic Manager.
"""

import argparse
import math
import os
import random
import sys
import time

try:
    import msvcrt
except ImportError:
    msvcrt = None

if sys.platform == "win32":
    import ctypes
else:
    ctypes = None


HERE = os.path.dirname(os.path.abspath(__file__))
CARLA_PYTHON_API = os.path.join(os.path.dirname(HERE), "carla")
if os.path.isdir(CARLA_PYTHON_API):
    sys.path.insert(0, CARLA_PYTHON_API)

import carla  # pylint: disable=wrong-import-position


if sys.platform == "win32" and ctypes is not None:
    class POINT(ctypes.Structure):
        _fields_ = [("x", ctypes.c_long), ("y", ctypes.c_long)]
else:
    POINT = None


class MouseLook:
    def __init__(self, enabled):
        self.enabled = bool(enabled and sys.platform == "win32" and ctypes is not None)
        self.user32 = ctypes.windll.user32 if self.enabled else None
        self.center_x = 0
        self.center_y = 0
        self.primed = False
        if self.enabled:
            self.center_x = int(self.user32.GetSystemMetrics(0) / 2)
            self.center_y = int(self.user32.GetSystemMetrics(1) / 2)
            self.user32.SetCursorPos(self.center_x, self.center_y)

    def delta(self):
        if not self.enabled or POINT is None:
            return 0.0, 0.0
        point = POINT()
        self.user32.GetCursorPos(ctypes.byref(point))
        dx = point.x - self.center_x
        dy = point.y - self.center_y
        self.user32.SetCursorPos(self.center_x, self.center_y)
        if not self.primed:
            self.primed = True
            return 0.0, 0.0
        return float(dx), float(dy)


class ThirdPersonCamera:
    def __init__(self, args):
        self.distance = args.camera_distance
        self.height = args.camera_height
        self.pitch = args.camera_pitch
        self.smoothing = max(args.camera_smoothing, 0.0)
        self.yaw_offset = 0.0
        self.location = None
        self.yaw = None

    def update(self, world, actor, delta_time, snap=False):
        transform = actor.get_transform()
        yaw = transform.rotation.yaw + self.yaw_offset
        yaw_rad = math.radians(yaw)
        target_x = transform.location.x - math.cos(yaw_rad) * self.distance
        target_y = transform.location.y - math.sin(yaw_rad) * self.distance
        target_z = transform.location.z + self.height

        if snap or self.location is None or self.smoothing <= 0.0:
            location = (target_x, target_y, target_z)
            camera_yaw = yaw
        else:
            alpha = 1.0 - math.exp(-delta_time / self.smoothing)
            location = (
                self.location[0] + (target_x - self.location[0]) * alpha,
                self.location[1] + (target_y - self.location[1]) * alpha,
                self.location[2] + (target_z - self.location[2]) * alpha,
            )
            yaw_delta = ((yaw - self.yaw + 180.0) % 360.0) - 180.0
            camera_yaw = self.yaw + yaw_delta * alpha

        self.location = location
        self.yaw = camera_yaw
        world.get_spectator().set_transform(
            carla.Transform(
                carla.Location(x=location[0], y=location[1], z=location[2]),
                carla.Rotation(pitch=self.pitch, yaw=camera_yaw, roll=0.0),
            )
        )


def place_spectator_in_front(world, actor, distance, height, pitch):
    transform = actor.get_transform()
    forward = transform.get_forward_vector()
    location = carla.Location(
        x=transform.location.x + forward.x * distance,
        y=transform.location.y + forward.y * distance,
        z=transform.location.z + height,
    )
    rotation = carla.Rotation(
        pitch=pitch,
        yaw=transform.rotation.yaw + 180.0,
        roll=0.0,
    )
    world.get_spectator().set_transform(carla.Transform(location, rotation))


class RouteFollower:
    def __init__(self, route, target_speed, tolerance, lookahead):
        self.route = route
        self.target_speed = target_speed
        self.tolerance = tolerance
        self.lookahead = lookahead
        self.index = 0

    def update(self, vehicle):
        location = vehicle.get_location()
        while self.index < len(self.route) - 1:
            if location.distance(self.route[self.index].transform.location) > self.tolerance:
                break
            self.index += 1

        target_index = min(self.index + self.lookahead, len(self.route) - 1)
        target = self.route[target_index].transform.location
        dx = target.x - location.x
        dy = target.y - location.y
        distance = math.sqrt(dx * dx + dy * dy)

        desired_yaw = math.degrees(math.atan2(dy, dx))
        yaw_error = ((desired_yaw - vehicle.get_transform().rotation.yaw + 180.0) % 360.0) - 180.0
        steer = max(-1.0, min(1.0, yaw_error / 35.0))

        speed = get_speed_kmh(vehicle)
        last_waypoint = self.index >= len(self.route) - 1
        if last_waypoint and distance < self.tolerance:
            control = carla.VehicleControl(throttle=0.0, steer=0.0, brake=1.0)
            return control, True
        if speed > self.target_speed + 5.0:
            control = carla.VehicleControl(throttle=0.0, steer=steer, brake=0.5)
        elif speed < self.target_speed:
            control = carla.VehicleControl(throttle=0.7, steer=steer, brake=0.0)
        else:
            control = carla.VehicleControl(throttle=0.2, steer=steer, brake=0.0)
        control.manual_gear_shift = False
        return control, False


class WheelSpinFix:
    def __init__(self, vehicle, sign=1.0, radius_override=0.0):
        self.vehicle = vehicle
        self.sign = sign
        self.radius_override = radius_override
        self.radius = 0.0
        self.angle = 0.0
        self.enabled = False

    def resolve_radius(self):
        if self.radius_override > 0.0:
            return self.radius_override
        try:
            physics = self.vehicle.get_physics_control()
            if len(physics.wheels) > 1:
                radius_cm = physics.wheels[1].wheel_radius
                if radius_cm > 0.0:
                    return radius_cm / 100.0
        except Exception:  # pylint: disable=broad-except
            pass
        return 0.35

    def enable(self):
        try:
            self.vehicle.set_wheel_animation_override(True)
            self.radius = self.resolve_radius()
            self.enabled = True
            print("Wheel animation override enabled for visual wheel spin fix.")
        except Exception as exc:  # pylint: disable=broad-except
            print("Warning: wheel animation override unavailable: {}".format(exc))
            self.enabled = False

    def update(self, delta_time):
        if not self.enabled:
            return
        if self.radius <= 0.0:
            self.radius = self.resolve_radius()
        speed_mps = get_speed_kmh(self.vehicle) / 3.6
        self.angle = (
            self.angle - self.sign * math.degrees(speed_mps * delta_time / self.radius)
        ) % 360.0
        try:
            self.vehicle.set_wheel_pitch_angle(
                carla.VehicleWheelLocation.Front_Wheel, self.angle
            )
            self.vehicle.set_wheel_pitch_angle(
                carla.VehicleWheelLocation.Back_Wheel, self.angle
            )
        except Exception as exc:  # pylint: disable=broad-except
            print("Warning: wheel pitch override failed, disabling: {}".format(exc))
            self.enabled = False

    def disable(self):
        if not self.enabled:
            return
        try:
            self.vehicle.set_wheel_animation_override(False)
        except Exception:  # pylint: disable=broad-except
            pass
        self.enabled = False


def parse_args():
    parser = argparse.ArgumentParser(
        description="Spawn a vehicle and drive it along a fixed waypoint route."
    )
    parser.add_argument("--host", default="localhost", help="CARLA server host")
    parser.add_argument("--port", type=int, default=2000, help="CARLA server port")
    parser.add_argument("--tm-port", type=int, default=8000, help="Traffic Manager port")
    parser.add_argument("--timeout", type=float, default=20.0, help="client timeout in seconds")
    parser.add_argument(
        "--vehicle",
        default="vehicle.tesla.model3",
        help="vehicle blueprint ID; falls back to a random vehicle if not found",
    )
    parser.add_argument("--route-start", type=int, default=0, help="spawn point index for route start")
    parser.add_argument(
        "--route-end",
        type=int,
        default=-1,
        help="spawn point index for route end; -1 selects the farthest point",
    )
    parser.add_argument("--route-step", type=float, default=2.0, help="waypoint spacing in meters")
    parser.add_argument("--target-speed", type=float, default=30.0, help="ego speed in km/h")
    parser.add_argument(
        "--route-tolerance",
        type=float,
        default=3.0,
        help="distance in meters to advance to the next waypoint",
    )
    parser.add_argument("--lookahead", type=int, default=3, help="number of waypoints to look ahead")
    parser.add_argument(
        "--traffic-count",
        type=int,
        default=0,
        help="number of additional autopilot vehicles to spawn",
    )
    parser.add_argument(
        "--speed-difference",
        type=float,
        default=0.0,
        help="traffic speed offset in percent; negative values drive faster",
    )
    parser.add_argument(
        "--fix-rear-wheel",
        action="store_true",
        help="visually spin both wheels of a two-wheeled vehicle from Python",
    )
    parser.add_argument(
        "--wheel-spin-sign",
        type=float,
        default=1.0,
        help="wheel pitch direction; use -1 if the wheels spin backwards",
    )
    parser.add_argument(
        "--wheel-radius",
        type=float,
        default=0.0,
        help="override wheel radius in meters; 0 reads it from physics control",
    )
    parser.add_argument("--sync", action="store_true", help="run the world in synchronous mode")
    parser.add_argument("--no-rendering", action="store_true", help="server-side no-rendering mode")
    parser.add_argument(
        "--no-camera",
        action="store_true",
        help="do not move the spectator camera at all",
    )
    parser.add_argument(
        "--follow",
        action="store_true",
        help="keep the smoothed third-person spectator camera active",
    )
    parser.add_argument(
        "--mouse-look",
        action="store_true",
        help="orbit the camera with the mouse; requires --follow",
    )
    parser.add_argument(
        "--step",
        type=float,
        default=0.016,
        help="async camera/control loop interval in seconds",
    )
    parser.add_argument(
        "--camera-distance",
        type=float,
        default=5.0,
        help="third-person camera distance behind the ego vehicle",
    )
    parser.add_argument(
        "--camera-height",
        type=float,
        default=2.0,
        help="third-person camera height above the ego vehicle",
    )
    parser.add_argument(
        "--camera-pitch",
        type=float,
        default=-8.0,
        help="third-person camera pitch in degrees",
    )
    parser.add_argument(
        "--camera-smoothing",
        type=float,
        default=0.12,
        help="camera smoothing time constant; 0 disables smoothing",
    )
    parser.add_argument(
        "--mouse-sensitivity",
        type=float,
        default=0.15,
        help="degrees per mouse pixel when --mouse-look is enabled",
    )
    parser.add_argument(
        "--keyboard-yaw-speed",
        type=float,
        default=90.0,
        help="degrees per second for A/D or left/right arrows",
    )
    parser.add_argument(
        "--keyboard-pitch-speed",
        type=float,
        default=60.0,
        help="degrees per second for Q/E or up/down arrows",
    )
    parser.add_argument(
        "--keyboard-zoom-speed",
        type=float,
        default=4.0,
        help="meters per second for W/S",
    )
    return parser.parse_args()


def choose_color(blueprint):
    if blueprint.has_attribute("color"):
        colors = blueprint.get_attribute("color").recommended_values
        if colors:
            blueprint.set_attribute("color", random.choice(colors))


def get_ego_blueprint(world, requested_id):
    library = world.get_blueprint_library()
    blueprint = library.find(requested_id)
    if blueprint is not None:
        choose_color(blueprint)
        if blueprint.has_attribute("role_name"):
            blueprint.set_attribute("role_name", "autopilot_ego")
        return blueprint

    candidates = library.filter("vehicle.*")
    if not candidates:
        raise RuntimeError("No vehicle blueprints are available in this world")

    print("Blueprint '{}' not found; using a random vehicle".format(requested_id))
    blueprint = random.choice(candidates)
    choose_color(blueprint)
    return blueprint


def four_wheel_blueprints(world):
    result = []
    for blueprint in world.get_blueprint_library().filter("vehicle.*"):
        if not blueprint.has_attribute("number_of_wheels"):
            continue
        try:
            if int(blueprint.get_attribute("number_of_wheels")) == 4:
                result.append(blueprint)
        except (TypeError, ValueError):
            continue
    return result


def spawn_actor(world, blueprint, spawn_points, start_index=0):
    count = len(spawn_points)
    for offset in range(count):
        transform = spawn_points[(start_index + offset) % count]
        actor = world.try_spawn_actor(blueprint, transform)
        if actor is not None:
            return actor
    return None


def apply_world_settings(world, sync, no_rendering):
    original = world.get_settings()
    settings = world.get_settings()
    settings.synchronous_mode = sync
    settings.fixed_delta_seconds = 0.05 if sync else None
    settings.no_rendering_mode = no_rendering
    world.apply_settings(settings)
    return original


def get_speed_kmh(actor):
    velocity = actor.get_velocity()
    return 3.6 * math.sqrt(velocity.x ** 2 + velocity.y ** 2 + velocity.z ** 2)


def build_route(world, start_location, end_location, step, max_points=2000):
    waypoint_map = world.get_map()
    start = waypoint_map.get_waypoint(
        start_location, project_to_road=True, lane_type=carla.LaneType.Driving
    )
    end = waypoint_map.get_waypoint(
        end_location, project_to_road=True, lane_type=carla.LaneType.Driving
    )
    if start is None or end is None:
        raise RuntimeError("Could not project the route endpoints onto driving lanes")
    route = [start]
    visited = {(start.road_id, start.section_id, start.lane_id, round(start.s, 1))}
    current = start
    end_point = end.transform.location

    for _ in range(max_points):
        if current.transform.location.distance(end_point) < step * 2.0:
            break
        candidates = []
        for candidate in current.next(step):
            key = (candidate.road_id, candidate.section_id, candidate.lane_id, round(candidate.s, 1))
            if key not in visited:
                candidates.append((candidate, key))
        if not candidates:
            break
        current, key = min(
            candidates, key=lambda item: item[0].transform.location.distance(end_point)
        )
        route.append(current)
        visited.add(key)

    if len(route) < 2:
        raise RuntimeError("Failed to build a waypoint route between the selected spawn points")
    return route


def read_keyboard_camera_input(delta_time, yaw_speed, pitch_speed, zoom_speed):
    yaw = 0.0
    pitch = 0.0
    zoom = 0.0
    if msvcrt is None:
        return yaw, pitch, zoom

    while msvcrt.kbhit():
        char = msvcrt.getwch()
        if char in ("\x00", "\xe0"):
            char = msvcrt.getwch()
        code = ord(char)
        key = char.lower()

        if key == "a" or code == 75:
            yaw -= yaw_speed * delta_time
        elif key == "d" or code == 77:
            yaw += yaw_speed * delta_time
        elif key == "q" or code == 72:
            pitch += pitch_speed * delta_time
        elif key == "e" or code == 80:
            pitch -= pitch_speed * delta_time
        elif key == "w":
            zoom -= zoom_speed * delta_time
        elif key == "s":
            zoom += zoom_speed * delta_time

    return yaw, pitch, zoom


def main():
    args = parse_args()
    random.seed()

    client = carla.Client(args.host, args.port)
    client.set_timeout(args.timeout)
    world = client.get_world()

    traffic_manager = client.get_trafficmanager(args.tm_port)
    traffic_manager.set_synchronous_mode(args.sync)
    traffic_manager.set_global_distance_to_leading_vehicle(2.5)
    traffic_manager.global_percentage_speed_difference(args.speed_difference)

    original_settings = apply_world_settings(world, args.sync, args.no_rendering)
    actors = []
    camera = ThirdPersonCamera(args) if args.follow and not args.no_camera else None
    mouse_look = MouseLook(args.mouse_look and camera is not None)
    wheel_fix = None

    try:
        spawn_points = world.get_map().get_spawn_points()
        if not spawn_points:
            raise RuntimeError("The current map has no vehicle spawn points")

        shuffled_points = list(spawn_points)
        random.shuffle(shuffled_points)

        start_index = args.route_start % len(shuffled_points)
        if args.route_end < 0:
            end_spawn = max(
                shuffled_points,
                key=lambda point: point.location.distance(shuffled_points[start_index].location),
            )
        else:
            end_spawn = shuffled_points[args.route_end % len(shuffled_points)]

        ego = spawn_actor(
            world,
            get_ego_blueprint(world, args.vehicle),
            [shuffled_points[start_index]] + shuffled_points,
        )
        if ego is None:
            raise RuntimeError("Failed to spawn the ego vehicle")
        actors.append(ego)
        ego.set_autopilot(False)

        if args.fix_rear_wheel:
            wheel_fix = WheelSpinFix(
                ego, args.wheel_spin_sign, args.wheel_radius
            )
            wheel_fix.enable()

        if not args.no_camera:
            if camera is not None:
                camera.yaw_offset = 180.0
                camera.update(world, ego, 0.0, snap=True)
            else:
                place_spectator_in_front(
                    world, ego, args.camera_distance, args.camera_height, args.camera_pitch
                )

        route = build_route(
            world,
            ego.get_location(),
            end_spawn.location,
            args.route_step,
        )
        follower = RouteFollower(
            route,
            args.target_speed,
            args.route_tolerance,
            max(1, args.lookahead),
        )

        traffic_blueprints = four_wheel_blueprints(world)
        if args.traffic_count > 0 and not traffic_blueprints:
            print("Warning: no four-wheel vehicle blueprints found; skipping traffic")
        for index in range(args.traffic_count):
            blueprint = random.choice(traffic_blueprints)
            choose_color(blueprint)
            npc = spawn_actor(world, blueprint, shuffled_points, index + 1)
            if npc is not None:
                actors.append(npc)
                npc.set_autopilot(True, args.tm_port)

        print("Ego vehicle: {}".format(ego.type_id))
        print("Fixed route: {} waypoints, target speed {} km/h".format(
            len(route), args.target_speed
        ))
        print("Press Ctrl+C to stop.")
        if camera is not None:
            print("Camera: A/D or arrows orbit, Q/E pitch, W/S zoom.")
            if mouse_look.enabled:
                print("Mouse look enabled; the cursor is recentered every frame.")
        elif not args.no_camera:
            print("Spectator placed in front of the ego vehicle once; no follow.")

        previous_time = time.perf_counter()
        last_print = previous_time
        while True:
            current_time = time.perf_counter()
            delta_time = min(current_time - previous_time, 0.1)
            previous_time = current_time

            if camera is not None:
                key_yaw, key_pitch, key_zoom = read_keyboard_camera_input(
                    delta_time,
                    args.keyboard_yaw_speed,
                    args.keyboard_pitch_speed,
                    args.keyboard_zoom_speed,
                )
                mouse_dx, mouse_dy = mouse_look.delta()
                camera.yaw_offset += mouse_dx * args.mouse_sensitivity + key_yaw
                camera.pitch += -mouse_dy * args.mouse_sensitivity + key_pitch
                camera.pitch = max(-60.0, min(10.0, camera.pitch))
                camera.distance = max(1.5, min(30.0, camera.distance + key_zoom))
                camera.update(world, ego, delta_time)

            control, route_done = follower.update(ego)
            ego.apply_control(control)

            if wheel_fix is not None:
                wheel_fix.update(delta_time)

            if args.sync:
                world.tick()
            else:
                time.sleep(args.step)

            if route_done:
                print("Route finished.")
                break

            if current_time - last_print >= 1.0:
                location = ego.get_location()
                print(
                    "waypoint={:4d}/{:4d}  speed={:6.1f} km/h  location=({:7.2f}, {:7.2f}, {:6.2f})".format(
                        follower.index,
                        len(route) - 1,
                        get_speed_kmh(ego),
                        location.x,
                        location.y,
                        location.z,
                    )
                )
                last_print = current_time

    except KeyboardInterrupt:
        print("\nStopping fixed-route demo...")
    finally:
        if wheel_fix is not None:
            wheel_fix.disable()
        for actor in reversed(actors):
            if actor is not None and actor.is_alive:
                actor.destroy()
        traffic_manager.set_synchronous_mode(False)
        world.apply_settings(original_settings)


if __name__ == "__main__":
    main()
