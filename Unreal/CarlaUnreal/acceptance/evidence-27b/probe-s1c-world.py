"""Statement 1, part C: census of the live CARLA world, taken straight from the
simulator (not from the backend's own status), so "the session is still alive"
means real actors in a real world. Read-only: only reads, never spawns."""
import sys
import carla

client = carla.Client('127.0.0.1', 2000)
client.set_timeout(30.0)
world = client.get_world()
print('server version', client.get_server_version(), 'client', client.get_client_version())
print('map          ', world.get_map().name)
settings = world.get_settings()
print('settings     ', 'sync', settings.synchronous_mode, 'fixed_delta',
      settings.fixed_delta_seconds, 'substepping', settings.substepping,
      'max_substep', settings.max_substeps, 'max_substep_delta', settings.max_substep_delta_time)

vehicles, walkers, others = [], [], []
for actor in world.get_actors():
    if actor.type_id.startswith('vehicle.'):
        vehicles.append(actor)
    elif actor.type_id.startswith('walker.'):
        walkers.append(actor)
    else:
        others.append(actor)
print('vehicles', len(vehicles), 'walkers', len(walkers), 'other', len(others))
for actor in vehicles:
    role = actor.attributes.get('role_name', '')
    transform = actor.get_transform()
    velocity = actor.get_velocity()
    speed = (velocity.x ** 2 + velocity.y ** 2 + velocity.z ** 2) ** 0.5 * 3.6
    print(f'  vehicle id={actor.id:<5} {actor.type_id:<28} role={role:<18} '
          f'loc=({transform.location.x:8.2f},{transform.location.y:8.2f}) speed={speed:6.2f} km/h')

# tick the world twice from the outside: if the backend's runner still owns the
# session, the tick counter must keep moving between two reads
frame_a = world.get_snapshot().frame
import time
time.sleep(3.0)
frame_b = world.get_snapshot().frame
print('world frame', frame_a, '->', frame_b, 'delta', frame_b - frame_a)
