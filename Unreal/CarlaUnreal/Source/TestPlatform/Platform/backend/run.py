"""Start the configuration backend.

    python run.py

Do not hard-code an interpreter here: launch.ps1 is the one launch path and it
resolves which Python to use (its -Python parameter, the config file's pythonExe
or condaRoot+condaEnv, then PATH) and says so in its own output.

Environment:
    TESTPLATFORM_PORT   listen port (default 8765)
    TESTPLATFORM_HOST   bind address (default 127.0.0.1)
    CARLA_HOST/PORT     simulator to probe (default 127.0.0.1:2000)
    CARLA_MAPS_DIR      Content/Carla/Maps of the UE project
                        (launch.ps1 exports it from backend.json's carlaMapsDir)
    CARLA_ROOT          CARLA checkout, for PythonAPI/carla/agents
                        (launch.ps1 exports it from backend.json's carlaRoot)
"""
from __future__ import annotations

import sys
from pathlib import Path

import uvicorn

sys.path.insert(0, str(Path(__file__).resolve().parent))

from app import carla_bridge, paths, preflight  # noqa: E402


def _acquire_single_instance_mutex(port: int):
    """Acquire an OS-level per-port single-instance mutex on Windows.

    Returns the handle (which must stay alive for the process lifetime) or None
    on non-Windows platforms. Returns False if another backend instance already
    owns the mutex for this port.
    """
    if sys.platform != "win32":
        return None
    import ctypes
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateMutexW.argtypes = [wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR]
    kernel32.CreateMutexW.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    name = f"Local\\CarlaTestPlatformBackend_Run_{port}"
    handle = kernel32.CreateMutexW(None, True, name)
    err = ctypes.get_last_error()
    if not handle:
        return None
    # ERROR_ALREADY_EXISTS (183): another backend process already holds this port.
    if err == 183:
        kernel32.CloseHandle(handle)
        return False
    return handle


if __name__ == "__main__":
    _instance_mutex = _acquire_single_instance_mutex(paths.API_PORT)
    if _instance_mutex is False:
        print(
            f"端口 {paths.API_PORT} 已有 TestPlatform 后端实例正在运行，自动跳过重复启动。",
            file=sys.stderr,
        )
        sys.exit(0)
    print(f"backend     http://{paths.API_HOST}:{paths.API_PORT}")
    print(f"carla probe {paths.CARLA_HOST}:{paths.CARLA_PORT}")
    print(f"maps        {paths.MAPS_DIR}")
    print(f"carla root  {paths.CARLA_ROOT}")
    print(f"tools       {paths.TOOLS_DIR}")
    # Before the preflight can talk to the simulator: the native client
    # prints a version-mismatch warning from get_world(), and the operator
    # asked for that noise to be gone. The filter drops exactly that block
    # and lets everything else through (see carla_bridge.install_stderr_filter).
    if not carla_bridge.install_stderr_filter():
        print("提示：stderr 过滤器安装失败，版本不匹配告警仍会出现在终端",
              file=sys.stderr)
    # Preflight before uvicorn imports the app: a missing tools/ module or an
    # incompatible carla client must be a readable launch error, not a deferred
    # ModuleNotFoundError when a map is opened or a silent death on first RPC.
    try:
        preflight.run_preflight()
    except preflight.PreflightError as exc:
        print(f"\n{exc}\n", file=sys.stderr)
        sys.exit(2)
    uvicorn.run(
        "app.main:app",
        host=paths.API_HOST,
        port=paths.API_PORT,
        reload=False,
        log_level="info",
    )
