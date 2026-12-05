"""Path and environment configuration for the test platform backend."""
from __future__ import annotations

import os
from pathlib import Path

# Source/TestPlatform/Platform/
PROJECT_ROOT = Path(__file__).resolve().parents[2]
BACKEND_DIR = PROJECT_ROOT / "backend"
DATA_DIR = BACKEND_DIR / "data"
ROUTES_DIR = DATA_DIR / "routes"
CACHE_DIR = DATA_DIR / "cache"
PREVIEW_CACHE = CACHE_DIR / "previews"
TOOLS_DIR = PROJECT_ROOT / "tools"
RUNS_DIR = PROJECT_ROOT / "runs"


def _configured(name: str, default: Path) -> Path:
    """One of the two external paths this backend can be pointed at.

    The environment variable wins: launch.ps1 exports CARLA_MAPS_DIR / CARLA_ROOT
    from the config file's carlaMapsDir / carlaRoot keys, and the UE client writes
    those keys. Only when nothing is exported does a layout-derived default apply,
    and the default is *discovered* from this file's own location rather than
    written as a machine-literal path, so a copy of the project on another drive
    gets its own content and a backend moved out of any project gets an honest
    "no maps here" instead of silently reading somebody else's tree.
    """
    raw = os.environ.get(name)
    if raw is None or raw.strip() == "":
        return default
    return Path(raw.strip())


def _find_up(start: Path, marker: str) -> Path:
    """First ancestor of `start` that contains `marker`, else `start`.

    Counted `.parents[N]` indices are not usable here: the depth depends on where
    the backend was copied to, and an index that does not exist raises IndexError
    at import time (observed: a backend at C:\\Temp\\x\\Platform\\backend died on
    `parents[4]`). Searching for a marker makes any depth work.
    """
    for candidate in (start, *start.parents):
        if (candidate / marker).exists():
            return candidate
    return start


# Unreal/CarlaUnreal next to us when the backend lives in a CARLA checkout. The
# marker is the .uproject itself, so the found directory *is* the UE project.
_DEFAULT_PROJECT = _find_up(PROJECT_ROOT, "CarlaUnreal.uproject")
# The checkout root: the first ancestor that has a PythonAPI/carla package.
_DEFAULT_WORKSPACE = _find_up(PROJECT_ROOT, "PythonAPI/carla")

# CARLA content of the UE project; launch.ps1 passes CARLA_MAPS_DIR.
MAPS_DIR = _configured("CARLA_MAPS_DIR", _DEFAULT_PROJECT / "Content" / "Carla" / "Maps")

# CARLA source tree: the pip wheel ships only the compiled `carla` module, so
# the navigation agents (BehaviorAgent/BasicAgent) are imported from here.
# launch.ps1 passes CARLA_ROOT.
CARLA_ROOT = _configured("CARLA_ROOT", _DEFAULT_WORKSPACE)
PYTHON_API_CARLA = CARLA_ROOT / "PythonAPI" / "carla"

# Large maps stay out of the picker: they take 10-30 s to stream in and break
# the "select a map, see it immediately" experience (confirmed with the user).
EXCLUDED_MAPS = {"Town11", "Town12", "Town13", "EmptyMap"}

# The selection UI offers exactly these (the simulator ships them as *_Opt).
# Two are verified end to end right now:
#   * Town10HD -- all 4 presets preview to state=preview.
#   * Town01   -- all 4 presets (loop 18 / arterial 36 / cross 38 / turns 48
#     waypoints) preview to state=preview on Content/Carla/Maps/Town01_Opt.umap,
#     each resolving a spawn pose. Verified live, preset by preset, not just by
#     the static xodr check.
# Town03 stays out until its presets match the shipped Town03_Opt.umap topology
# (the xodr has 369 roads, the umap 248, so entering it fails at "路线计划为空");
# the others have not been checked one by one. Each disabled map keeps its own
# comment line: uncommenting one line brings that map back to the picker.
ALLOWED_MAPS = [
    "Town01",
    # "Town02",
    # "Town03",  # xodr 369 条路 vs Town03_Opt.umap 248 条：点进去失败在「路线计划为空」
    # "Town04",
    # "Town05",
    # "Town06",
    # "Town07",
    "Town10HD",
    # "Town_C",
]

CARLA_HOST = os.environ.get("CARLA_HOST", "127.0.0.1")
CARLA_PORT = int(os.environ.get("CARLA_PORT", "2000"))
# Port the client-side Traffic Manager binds (CARLA's default is 8000). The TM is
# created *in this process* and registers itself with the server, so the port is
# a property of the backend, not of the simulator. It is configurable because two
# backends on one machine -- or a backend next to another tool's session -- would
# otherwise both want 8000, and the loser does not get a clean error: the *ego
# spawn* dies with "trying to create rpc server for traffic manager; but the
# system failed to create because of bind error" (observed 2026-12-04, round 13).
CARLA_TM_PORT = int(os.environ.get("CARLA_TM_PORT", "8000"))
API_HOST = os.environ.get("TESTPLATFORM_HOST", "127.0.0.1")
API_PORT = int(os.environ.get("TESTPLATFORM_PORT", "8765"))

for _d in (DATA_DIR, ROUTES_DIR, CACHE_DIR, PREVIEW_CACHE, RUNS_DIR):
    _d.mkdir(parents=True, exist_ok=True)

