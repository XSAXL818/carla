"""Round 26 acceptance harness helpers (read-only).

Every HTTP call and every verdict is appended to evidence files next to this
script, so the report can quote raw output instead of a paraphrase.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import time
import datetime
import urllib.error
import urllib.request

BASE = os.environ.get("A26_BASE", "http://127.0.0.1:8765")
EVD = os.path.dirname(os.path.abspath(__file__))
RESULTS = os.path.join(EVD, "results.jsonl")

WEATHER_FIELDS = [
    "cloudiness", "precipitation", "precipitation_deposits", "wind_intensity",
    "sun_azimuth_angle", "sun_altitude_angle", "fog_density", "fog_distance",
    "fog_falloff", "wetness", "scattering_intensity", "mie_scattering_scale",
    "rayleigh_scattering_scale", "dust_storm",
]

_TALLY = {"PASS": 0, "FAIL": 0, "UNVERIFIED": 0}


def ts() -> str:
    return datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]


def log(logname: str, line: str) -> None:
    path = os.path.join(EVD, logname)
    with open(path, "a", encoding="utf-8") as fh:
        fh.write(line + "\n")
    print(line, flush=True)


def http(method: str, path: str, body=None, raw_body: str | None = None,
         timeout: float = 300.0):
    data = None
    if raw_body is not None:
        data = raw_body.encode()
    elif body is not None:
        data = json.dumps(body, ensure_ascii=False).encode()
    req = urllib.request.Request(BASE + path, data=data, method=method,
                                 headers={"Content-Type": "application/json"})
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            raw = resp.read().decode("utf-8", "replace")
            code = resp.status
    except urllib.error.HTTPError as exc:
        raw = exc.read().decode("utf-8", "replace")
        code = exc.code
    dt = (time.time() - t0) * 1000.0
    try:
        parsed = json.loads(raw)
    except Exception:  # noqa: BLE001
        parsed = raw
    return code, parsed, raw, dt


def call(logname: str, method: str, path: str, body=None, raw_body=None,
         timeout: float = 300.0):
    code, parsed, raw, dt = http(method, path, body, raw_body, timeout)
    shown = raw_body if raw_body is not None else (
        "-" if body is None else json.dumps(body, ensure_ascii=False))
    log(logname, f"[{ts()}] {method} {path} body={shown} -> HTTP {code} in {dt:.0f} ms")
    log(logname, f"[{ts()}]     resp={raw[:1800]}")
    return code, parsed, raw, dt


def verdict(logname: str, name: str, ok: bool, expected: str, actual: str,
            script: str = "") -> bool:
    tag = "PASS" if ok else "FAIL"
    _TALLY[tag] += 1
    log(logname, f"[{ts()}] {tag} {name}")
    log(logname, f"[{ts()}]      expect: {expected}")
    log(logname, f"[{ts()}]      actual: {actual}")
    with open(RESULTS, "a", encoding="utf-8") as fh:
        fh.write(json.dumps({"script": script or os.path.basename(sys.argv[0]),
                             "name": name, "verdict": tag,
                             "expected": expected, "actual": actual,
                             "at": datetime.datetime.now().isoformat(
                                 timespec="seconds")}, ensure_ascii=False) + "\n")
    return ok


def note(logname: str, name: str, actual: str) -> None:
    _TALLY["UNVERIFIED"] += 1
    log(logname, f"[{ts()}] UNVERIFIED {name}")
    log(logname, f"[{ts()}]      actual: {actual}")
    with open(RESULTS, "a", encoding="utf-8") as fh:
        fh.write(json.dumps({"script": os.path.basename(sys.argv[0]),
                             "name": name, "verdict": "UNVERIFIED",
                             "actual": actual,
                             "at": datetime.datetime.now().isoformat(
                                 timespec="seconds")}, ensure_ascii=False) + "\n")


def probe(tag: str, logname: str, timeout: float = 90.0) -> dict | None:
    """Independent second-client snapshot of the live world (not the backend's)."""
    out = subprocess.run([sys.executable, os.path.join(EVD, "probe_world.py")],
                         capture_output=True, text=True, timeout=timeout)
    line = out.stdout.strip()
    if out.returncode != 0 or not line:
        log(logname, f"[{ts()}] PROBE {tag} FAILED rc={out.returncode} "
                     f"stdout={out.stdout.strip()[:300]} stderr={out.stderr.strip()[:500]}")
        return None
    data = json.loads(line)
    with open(os.path.join(EVD, f"probe_{tag}.json"), "w", encoding="utf-8") as fh:
        json.dump(data, fh, ensure_ascii=False, indent=1)
    log(logname, f"[{ts()}] PROBE {tag}: frame={data.get('frame')} "
                 f"elapsed={data.get('elapsed_s')} map={data.get('map')} "
                 f"vehicles={[(v['id'], v['type']) for v in data.get('vehicles', [])]} "
                 f"camera_sensors={data.get('cameras')} spectator={data.get('spectator')} "
                 f"cloudiness={data.get('weather', {}).get('cloudiness')} "
                 f"settings={data.get('settings')}")
    return data


def wait_state(logname: str, wanted: tuple[str, ...], timeout_s: float = 240.0,
               poll_s: float = 0.5) -> dict:
    deadline = time.time() + timeout_s
    last = {}
    while time.time() < deadline:
        code, parsed, _raw, _dt = http("GET", "/sessions/current", timeout=30.0)
        if code == 200 and isinstance(parsed, dict):
            last = parsed
            if parsed.get("state") in wanted:
                return parsed
            if parsed.get("state") == "error":
                return parsed
        time.sleep(poll_s)
    return last


def done(script: str) -> None:
    log(os.path.basename(script) + ".log",
        f"[{ts()}] SUMMARY {script}: PASS={_TALLY['PASS']} FAIL={_TALLY['FAIL']} "
        f"UNVERIFIED={_TALLY['UNVERIFIED']}")
    print(f"SUMMARY {script}: {_TALLY}", flush=True)
