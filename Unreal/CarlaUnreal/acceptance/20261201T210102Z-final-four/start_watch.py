import json
import time
import urllib.request

BASE = 'http://127.0.0.1:8765'


def call(m, p, b=None):
    d = json.dumps(b).encode() if b is not None else None
    r = urllib.request.Request(BASE + p, data=d, method=m,
                               headers={'Content-Type': 'application/json'})
    with urllib.request.urlopen(r, timeout=60) as x:
        return x.status, json.loads(x.read())


st = call('GET', '/sessions/current')[1]
sid = st['id']
print('start', call('POST', f'/sessions/{sid}/start', {})[0], 'sid', sid, flush=True)
t0 = time.time()
last = None
path = []
s = st
while time.time() - t0 < 180:
    s = call('GET', '/sessions/current')[1]
    key = (s['state'], s['tick_hz'], s['fixed_delta'], s['run_degraded'], s['preview_degraded'])
    if key != last:
        line = (f"+{time.time()-t0:5.1f}s state={s['state']} tick={s['tick']} "
                f"sim={s['sim_time']} tick_hz={s['tick_hz']} fixed={s['fixed_delta']} "
                f"rdeg={s['run_degraded']} pdeg={s['preview_degraded']}")
        print(line, flush=True)
        path.append(line)
        last = key
    if s['state'] == 'running' and s['run_degraded']:
        print('DEGRADED; waiting 4s for panel frame', flush=True)
        time.sleep(4)
        break
    if s['state'] in ('error', 'stopped'):
        break
    time.sleep(1)
open('run-degrade-watch.log', 'w').write('\n'.join(path))
print('final', json.dumps({k: s.get(k) for k in
                           ('id', 'state', 'tick', 'sim_time', 'tick_hz', 'fixed_delta',
                            'run_degraded', 'preview_degraded', 'error')}, indent=1))
