"""Thin HTTP driver for the TestPlatform backend (acceptance purposes only)."""
import argparse
import json
import sys
import time
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:8765"


def call(method, path, body=None, timeout=60):
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(BASE + path, data=data, method=method,
                                 headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            raw = r.read().decode("utf-8")
            return r.status, json.loads(raw) if raw else None
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", "replace")
        return exc.code, raw


def status():
    return call("GET", "/sessions/current", timeout=10)


def poll_until(pred, timeout, interval=1.0, label=""):
    t0 = time.time()
    last = None
    while time.time() - t0 < timeout:
        code, st = status()
        if code != 200:
            print(f"[{time.time():.1f}] status HTTP {code}: {st}", flush=True)
            time.sleep(interval)
            continue
        state = st.get("state")
        key = (state, st.get("tick_hz"), st.get("fixed_delta"),
               st.get("preview_degraded"), st.get("run_degraded"), st.get("tick"))
        if last != key:
            print(f"[+{time.time()-t0:6.1f}s] state={state} tick_hz={st.get('tick_hz')} "
                  f"fixed_delta={st.get('fixed_delta')} preview_degraded={st.get('preview_degraded')} "
                  f"run_degraded={st.get('run_degraded')} tick={st.get('tick')} "
                  f"sim={st.get('sim_time')}", flush=True)
            last = key
        if pred(st):
            return st
        time.sleep(interval)
    raise SystemExit(f"timeout after {timeout}s waiting for {label}")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("preview")
    p.add_argument("--map", default="Town10HD")
    p.add_argument("--hz", type=float, default=0.033333)
    p.add_argument("--timeout", type=float, default=240)

    p = sub.add_parser("start")
    p.add_argument("--timeout", type=float, default=120)

    p = sub.add_parser("stop")
    p.add_argument("--timeout", type=float, default=180)

    sub.add_parser("status")

    p = sub.add_parser("watch")
    p.add_argument("--seconds", type=float, default=60)
    p.add_argument("--out", required=True)

    args = ap.parse_args()

    if args.cmd == "status":
        print(json.dumps(status()[1], indent=2))
        return

    if args.cmd == "preview":
        cfg = {
            "map": args.map,
            "weather": {"preset": "ClearNoon"},
            "traffic": {"preset": "light", "autopilot": True},
            "run": {"sync_mode": True, "fixed_delta_seconds": args.hz,
                    "record": True, "max_duration_s": 90},
        }
        code, body = call("POST", "/sessions/preview_map", cfg)
        print(f"POST /sessions/preview_map -> {code}")
        print(json.dumps(body, indent=2)[:1200])
        st = poll_until(lambda s: s.get("state") in ("preview", "error", "stopped"),
                        args.timeout, label="preview")
        print(json.dumps({k: st.get(k) for k in
                          ("id", "state", "tick_hz", "fixed_delta", "preview_degraded",
                           "run_degraded", "tick", "events")}, indent=2))
        return

    if args.cmd == "start":
        code, st = status()
        sid = (st or {}).get("id")
        code, body = call("POST", f"/sessions/{sid}/start", {})
        print(f"POST /sessions/{sid}/start -> {code}")
        print(json.dumps(body, indent=2)[:1200] if isinstance(body, dict) else body)
        st = poll_until(lambda s: s.get("state") in ("running", "error", "stopped"),
                        args.timeout, label="running")
        print(json.dumps({k: st.get(k) for k in
                          ("id", "state", "tick_hz", "fixed_delta", "preview_degraded",
                           "run_degraded", "tick", "sync_mode", "error")}, indent=2))
        return

    if args.cmd == "stop":
        code, st = status()
        sid = (st or {}).get("id")
        t0 = time.time()
        code, body = call("POST", f"/sessions/{sid}/stop", {}, timeout=240)
        print(f"POST /sessions/{sid}/stop -> {code} in {time.time()-t0:.1f}s")
        print(json.dumps(body, indent=2)[:1600] if isinstance(body, dict) else body)
        return

    if args.cmd == "watch":
        t0 = time.time()
        with open(args.out, "w", encoding="utf-8") as fh:
            while time.time() - t0 < args.seconds:
                code, st = status()
                row = {"wall": round(time.time(), 3), "http": code}
                if isinstance(st, dict):
                    for k in ("state", "tick", "sim_time", "tick_hz", "fixed_delta",
                              "preview_degraded", "run_degraded", "sync_mode"):
                        row[k] = st.get(k)
                fh.write(json.dumps(row) + "\n")
                fh.flush()
                time.sleep(0.5)
        print(f"watched {args.seconds}s -> {args.out}")


if __name__ == "__main__":
    main()
