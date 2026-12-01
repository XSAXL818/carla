"""Backend startup preflight.

Called by ``run.py`` before uvicorn imports the app, and again from the app's
startup event for anyone who runs ``uvicorn app.main:app`` directly. It turns two
"dies later, with no explanation" failure modes into a clear message at launch:

* a missing ``tools/render_map_preview.py``. ``app/preview.py`` imports it; when
  only ``backend/`` was copied the import failed at the first map preview, long
  after the operator clicked. The check names the file, where ``tools/`` belongs
  and how to restore it.
* an installed ``carla`` client whose major version differs from the simulator's.
  The RPC client only warns and then dies on the first real call; here the
  backend fails fast with both versions and a repair hint instead of silently
  exiting.

Both checks are world-free: a closed simulator is not an error, so only a
*reachable* simulator with a mismatched client fails the launch.
"""
from __future__ import annotations

import json

from . import paths


class PreflightError(RuntimeError):
    """A startup condition the operator has to fix; run.py exits non-zero."""


# Hard ceiling for the process's first CARLA handshake. The panel treats a
# backend that does not answer within its own window as failed, so startup gets
# a small, fixed slice of that budget and the rest of the probing happens after
# the server is already serving.
STARTUP_PROBE_BUDGET_S = 2.0


def preview_tool_path():
    return paths.TOOLS_DIR / "render_map_preview.py"


def check_tools() -> None:
    """Fail before the first preview instead of with a deferred ModuleNotFoundError."""
    tool = preview_tool_path()
    if tool.is_file():
        return
    raise PreflightError(
        "后端启动预检失败：缺少地图预览渲染模块。\n"
        f"  缺失文件：{tool}\n"
        f"  tools/ 目录应位于：{paths.PROJECT_ROOT / 'tools'}\n"
        "  修复：从完整仓库恢复该文件（例如 "
        "git checkout -- Unreal/CarlaUnreal/Source/TestPlatform/Platform/tools/"
        "render_map_preview.py），或重新运行 tools\\setup.ps1。\n"
        "  说明：只复制 backend/ 目录启动后端时不会带上 tools/；以前这会把 "
        "ModuleNotFoundError 推迟到用户点开地图时才暴露。"
    )


def _port_open(host: str, port: int, timeout: float = 0.3) -> bool:
    """Is anything listening? Cheap by design (see carla_bridge.port_open)."""
    from . import carla_bridge  # noqa: PLC0415

    return carla_bridge.port_open(host, port, timeout)


def _status_echo(status: dict) -> str:
    keys = ("connected", "host", "port", "server_version", "client_version",
            "client_package_version", "version_compatible", "version_error")
    return "  状态：" + json.dumps({k: status.get(k) for k in keys},
                                  ensure_ascii=False)


def _incompatible_message(status: dict) -> str:
    return (
        "后端启动预检失败：CARLA 客户端与模拟器版本不匹配。\n"
        f"  模拟器版本：{status.get('server_version')}\n"
        f"  客户端运行时版本：{status.get('client_version') or '(未知)'}\n"
        f"  carla 安装包版本：{status.get('client_package_version') or '(未知)'}\n"
        f"  原因：{status.get('version_error')}\n"
        "  修复：让后端解释器带上与模拟器同版本的 carla 客户端：\n"
        "    cmake --preset Release\n"
        "    cmake --build Build/Release --target carla-python-api-install\n"
        "    然后运行 tools\\setup.ps1 重新绑定 pythonExe/condaEnv。\n"
        + _status_echo(status)
    )


def _handshake_message(status: dict) -> str:
    return (
        "后端启动预检失败：检测到 CARLA 端口在监听，但版本握手失败。\n"
        f"  地址：{status.get('host')}:{status.get('port')}\n"
        f"  错误：{status.get('error')}\n"
        "  最常见的原因是 carla 客户端与模拟器主版本不一致（客户端只发一条 "
        "WARNING，随后首次调用即中断）。\n"
        "  修复：把后端解释器的 carla 客户端换成与模拟器同版本（1.x），"
        "再运行 tools\\setup.ps1。\n"
        + _status_echo(status)
    )


def check_carla_compatibility() -> dict:
    """Return the probe status; raise only for a reachable, incompatible server.

    The first handshake of a process is bounded by ``STARTUP_PROBE_BUDGET_S``:
    a simulator that is closed, still loading, or wedged must never hold up
    uvicorn's startup (the panel gives the whole launch a fixed window, and a
    probe that eats it makes a healthy backend look dead). When the budget runs
    out the status comes back ``pending`` with ``connected: false`` and the
    probe keeps running in the background -- ``/health`` answers immediately and
    ``carla_bridge.start_watcher()`` turns the connection on once CARLA is up.
    """
    from . import carla_bridge  # noqa: PLC0415  (keeps this module import-light)

    status = carla_bridge.status_bounded(STARTUP_PROBE_BUDGET_S)
    if status.get("connected"):
        if status.get("version_compatible") is False:
            raise PreflightError(_incompatible_message(status))
        return status
    # Simulator closed is normal (the config UI works without it). Only a port
    # that answers but cannot negotiate versions is a startup failure. A
    # `pending` result means the probe did not finish inside the budget, so
    # there is no error text to judge and the port check would only add its own
    # timeout to startup; `port_open: false` means the probe already asked.
    error = str(status.get("error") or "")
    if (not status.get("pending")
            and status.get("port_open") is not False
            and _port_open(paths.CARLA_HOST, paths.CARLA_PORT)
            and "version" in error.lower()):
        raise PreflightError(_handshake_message(status))
    return status


_ran_status: dict | None = None
_ran_at = 0.0
# How long an "offline" preflight result may be reused. run.py and the app's
# startup hook run seconds apart, and paying the probe timeout twice buys
# nothing: the watchdog is what notices a simulator that came up in between.
OFFLINE_REUSE_S = 30.0


def run_preflight(verbose: bool = True) -> dict:
    """Run every startup check; raises PreflightError with an operator message.

    Idempotent within a process: ``run.py`` runs it before uvicorn, and the app
    startup event calls it again for ``uvicorn app.main:app`` users; the second
    call reuses the first result instead of probing the simulator twice.
    """
    global _ran_status, _ran_at
    import time  # noqa: PLC0415

    now = time.time()
    # A successful *connected* check is stable; a "simulator closed" result is
    # reused for a short while and then re-probed, so a server that came up in
    # between is still checked before the app starts serving.
    if _ran_status is not None and (_ran_status.get("connected")
                                    or now - _ran_at < OFFLINE_REUSE_S):
        return _ran_status
    check_tools()
    status = check_carla_compatibility()
    if verbose:
        if status.get("connected"):
            print(f"preflight   CARLA {status.get('server_version')}  "
                  f"client {status.get('client_version') or '?'}  "
                  f"package {status.get('client_package_version') or '?'}")
        elif status.get("pending"):
            print("preflight   CARLA 未在 "
                  f"{STARTUP_PROBE_BUDGET_S:.0f} 秒内应答（后台继续重试；"
                  "配置界面仍可用）")
        else:
            print("preflight   CARLA 未运行（跳过版本检查；配置界面仍可用）")
    _ran_status = status
    _ran_at = now
    return status
