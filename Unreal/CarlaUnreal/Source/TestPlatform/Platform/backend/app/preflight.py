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
import socket

from . import paths


class PreflightError(RuntimeError):
    """A startup condition the operator has to fix; run.py exits non-zero."""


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


def _port_open(host: str, port: int, timeout: float = 1.5) -> bool:
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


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
    """Return the probe status; raise only for a reachable, incompatible server."""
    from . import carla_bridge  # noqa: PLC0415  (keeps this module import-light)

    status = carla_bridge.status(force=True)
    if status.get("connected"):
        if status.get("version_compatible") is False:
            raise PreflightError(_incompatible_message(status))
        return status
    # Simulator closed is normal (the config UI works without it). Only a port
    # that answers but cannot negotiate versions is a startup failure.
    error = str(status.get("error") or "")
    if _port_open(paths.CARLA_HOST, paths.CARLA_PORT) and "version" in error.lower():
        raise PreflightError(_handshake_message(status))
    return status


_ran_status: dict | None = None


def run_preflight(verbose: bool = True) -> dict:
    """Run every startup check; raises PreflightError with an operator message.

    Idempotent within a process: ``run.py`` runs it before uvicorn, and the app
    startup event calls it again for ``uvicorn app.main:app`` users; the second
    call reuses the first result instead of probing the simulator twice.
    """
    global _ran_status
    # A successful *connected* check is stable; a "simulator closed" result is
    # re-probed on the next call so a server that came up in between is still
    # checked before the app starts serving.
    if _ran_status is not None and _ran_status.get("connected"):
        return _ran_status
    check_tools()
    status = check_carla_compatibility()
    if verbose:
        if status.get("connected"):
            print(f"preflight   CARLA {status.get('server_version')}  "
                  f"client {status.get('client_version') or '?'}  "
                  f"package {status.get('client_package_version') or '?'}")
        else:
            print("preflight   CARLA 未运行（跳过版本检查；配置界面仍可用）")
    _ran_status = status
    return status
