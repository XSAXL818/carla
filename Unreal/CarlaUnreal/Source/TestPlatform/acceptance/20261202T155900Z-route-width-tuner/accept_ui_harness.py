"""Independent acceptance harness for Platform/tools/route_width_tuner.py.

Loads the delivered module as-is (no edits), drives it offscreen, screenshots the
real widget, and checks the behaviour the task asks for:
  * header shows backend / session / lane width;
  * dragging a slider posts and the backend reads back the new value;
  * switching mode to lane_ratio disables the pixel sliders but keeps numbers;
  * "复制常量" puts a pasteable Python constant block on the clipboard;
  * "恢复默认" restores 26/12/0.10/pixels;
  * an unreachable backend greys the window out with a red dot instead of dying.
Run with QT_QPA_PLATFORM=offscreen.
"""
import importlib.util
import json
import pathlib
import sys
import time
import urllib.request

from PySide6.QtWidgets import QApplication

EV = pathlib.Path(__file__).resolve().parent
TOOL = pathlib.Path(r"C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal"
                    r"\Source\TestPlatform\Platform\tools\route_width_tuner.py")
BASE = "http://127.0.0.1:8765"


def get_route(base=BASE):
    with urllib.request.urlopen(base + "/route/width", timeout=5) as r:
        return json.loads(r.read().decode("utf-8"))


def pump(app, seconds):
    end = time.time() + seconds
    while time.time() < end:
        app.processEvents()
        time.sleep(0.02)


def load_module():
    spec = importlib.util.spec_from_file_location("route_width_tuner_accept", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    app = QApplication(sys.argv[:1])
    module = load_module()
    out = {}

    win = module.TunerWindow(BASE)
    win.show()
    pump(app, 2.5)
    out["title"] = win.windowTitle()
    out["connected"] = win._connected
    out["conn_label"] = win.conn.text()
    out["dot_style"] = win.dot.styleSheet()
    out["session_label"] = win.session_label.text()
    out["lane_label"] = win.lane_label.text()
    out["follow_value"] = win.follow_value.text()
    out["overview_value"] = win.overview_value.text()
    out["ratio_value"] = win.ratio_value.text()
    out["derived_follow"] = [w.text() for w in (win.derived_m[0], win.derived_pct[0], win.derived_px[0])]
    out["derived_overview"] = [w.text() for w in (win.derived_m[1], win.derived_pct[1], win.derived_px[1])]
    win.grab().save(str(EV / "accept_tuner_ui.png"))

    # drag the follow slider to 16.0 px
    win.follow_slider.setValue(160)
    pump(app, 2.0)
    out["after_drag_follow_value"] = win.follow_value.text()
    out["after_drag_backend"] = get_route()["follow_px"]
    out["after_drag_derived_follow_m"] = win.derived_m[0].text()

    # switch to lane_ratio
    win.rb_ratio.setChecked(True)
    pump(app, 2.0)
    out["ratio_mode_backend"] = get_route()["mode"]
    out["pixel_sliders_enabled_in_ratio"] = [win.follow_slider.isEnabled(),
                                             win.overview_slider.isEnabled()]
    out["ratio_slider_enabled_in_ratio"] = win.ratio_slider.isEnabled()
    win.ratio_slider.setValue(50)   # 0.50
    pump(app, 2.0)
    out["ratio_value"] = win.ratio_value.text()
    out["ratio_backend"] = get_route()["lane_ratio"]
    out["derived_after_ratio"] = [w.text() for w in (win.derived_m[0], win.derived_pct[0], win.derived_px[0])]
    win.grab().save(str(EV / "accept_tuner_ui_ratio.png"))

    # copy constants
    win._on_copy()
    pump(app, 0.4)
    out["clipboard"] = QApplication.clipboard().text()

    # reset to defaults
    win._on_reset()
    pump(app, 2.0)
    doc = get_route()
    out["after_reset"] = {k: doc[k] for k in ("mode", "follow_px", "overview_px", "lane_ratio")}
    out["after_reset_widgets"] = [win.follow_value.text(), win.overview_value.text(),
                                  win.ratio_value.text(), win.rb_pixels.isChecked()]
    win.close()

    # unreachable backend
    offline = module.TunerWindow("http://127.0.0.1:8799")
    offline.show()
    pump(app, 2.5)
    out["offline_connected"] = offline._connected
    out["offline_conn_label"] = offline.conn.text()
    out["offline_dot_style"] = offline.dot.styleSheet()
    out["offline_widgets_enabled"] = [offline.follow_slider.isEnabled(),
                                      offline.reset_btn.isEnabled(),
                                      offline.copy_btn.isEnabled()]
    out["offline_still_alive"] = offline.isVisible()
    offline.grab().save(str(EV / "accept_tuner_ui_offline.png"))
    offline.close()

    (EV / "accept_ui_harness.json").write_text(
        json.dumps(out, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(out, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
