"""路线线宽实时调节工具 (route overlay width tuner).

A small PySide6 front-end for the backend's ``GET/POST /route/width``:
drag a slider, the running CARLA session repaints the route overlay with the new
width on its next tick. The tool never imports ``carla`` and never touches the
simulator -- it is an HTTP client, so it is safe to leave open next to a live
session.

    python Platform/tools/route_width_tuner.py [--backend http://127.0.0.1:8765]

Two width modes (the backend owns both formulas; this window only displays them):

* 屏幕像素  -- ``pixels``: the calibrated behaviour, a constant *screen* width
  (26 px in the chase view, 12 px in the map overview);
* 车道比例  -- ``lane_ratio``: a fraction of the lane width, independent of the
  camera distance.

The 折算 (derived) block is copied verbatim from the backend's response, so the
metres/percentages shown here are the ones the drawing loop is using, not a
second implementation that can drift.

Only the standard library is used for HTTP (``urllib.request``); PySide6 is the
only third-party import. All requests run off the GUI thread, and every failure
is caught and shown as a red dot instead of an exception.
"""
from __future__ import annotations

import argparse
import json
import sys
import urllib.error
import urllib.request

from PySide6.QtCore import QObject, QRunnable, Qt, QThreadPool, QTimer, Signal
from PySide6.QtGui import QColor, QPalette
from PySide6.QtWidgets import (
    QApplication,
    QButtonGroup,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QPushButton,
    QRadioButton,
    QSlider,
    QVBoxLayout,
    QWidget,
)

DEFAULT_BACKEND = "http://127.0.0.1:8765"
POLL_INTERVAL_MS = 2000
DEBOUNCE_MS = 100

# Slider scales: integer ticks -> engineering units.
PX_MIN, PX_MAX, PX_STEP = 10, 2000, 10.0          # 10..2000 -> 1.0..200.0 px
RATIO_MIN, RATIO_MAX, RATIO_STEP = 1, 300, 100.0  # 1..300  -> 0.01..3.00

STYLE = """
QWidget { background: #1e1f22; color: #d7dae0; font-size: 12px; }
QFrame#card { background: #26282c; border: 1px solid #34373d; border-radius: 6px; }
QLabel#hint { color: #8b909a; }
QLabel#value { color: #7fd1c7; font-weight: 600; }
QLabel#title { color: #e8eaee; font-size: 14px; font-weight: 600; }
QLabel#sect { color: #8b909a; }
QRadioButton { spacing: 6px; }
QSlider::groove:horizontal { height: 5px; background: #3a3d44; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #36a99a; border-radius: 2px; }
QSlider::handle:horizontal { width: 13px; margin: -5px 0; border-radius: 6px;
                             background: #7fd1c7; }
QSlider::groove:horizontal:disabled { background: #2c2e33; }
QSlider::sub-page:horizontal:disabled { background: #34373d; }
QSlider::handle:horizontal:disabled { background: #4a4e57; }
QPushButton { background: #303338; border: 1px solid #3d4148; border-radius: 4px;
              padding: 5px 12px; }
QPushButton:hover { background: #3a3e45; }
QPushButton:disabled { color: #6b707a; background: #26282c; }
"""


class RequestFailed(RuntimeError):
    """A request that did not produce a JSON document.

    ``status`` is the HTTP status when the server answered at all; a 4xx is a
    rejected setting (the backend still works), a connection error is not.
    """

    def __init__(self, message: str, status: int | None = None):
        super().__init__(message)
        self.status = status


def _http_json(url: str, payload: dict | None = None, timeout: float = 4.0) -> dict:
    """GET (payload None) or POST one JSON document. Raises RequestFailed."""
    headers = {"Accept": "application/json"}
    data = None
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    request = urllib.request.Request(
        url, data=data, headers=headers,
        method="POST" if payload is not None else "GET")
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            body = response.read().decode("utf-8", errors="replace")
    except urllib.error.HTTPError as exc:
        # FastAPI puts the Chinese explanation in {"detail": ...}; show it
        # instead of the bare "HTTP Error 400".
        detail = None
        try:
            parsed = json.loads(exc.read().decode("utf-8", errors="replace"))
            if isinstance(parsed, dict):
                detail = parsed.get("detail")
        except Exception:  # noqa: BLE001
            detail = None
        raise RequestFailed(str(detail or f"HTTP {exc.code}"), exc.code) from exc
    except Exception as exc:  # noqa: BLE001  (URLError, timeout, DNS, ...)
        raise RequestFailed(str(exc)) from exc
    try:
        doc = json.loads(body)
    except ValueError as exc:
        raise RequestFailed(f"返回体不是 JSON：{exc}") from exc
    if not isinstance(doc, dict):
        raise RequestFailed("后端返回的不是 JSON 对象")
    return doc


class _Signals(QObject):
    finished = Signal(str, bool, object)   # kind, ok, payload-or-RequestFailed


class _Worker(QRunnable):
    """One HTTP call on the thread pool; the GUI only ever sees a signal."""

    def __init__(self, kind: str, url: str, payload: dict | None):
        super().__init__()
        self.kind = kind
        self.url = url
        self.payload = payload
        self.signals = _Signals()

    def run(self) -> None:
        try:
            doc = _http_json(self.url, self.payload)
        except Exception as exc:  # noqa: BLE001  (never let a request kill the UI)
            self._emit(False, exc)
            return
        self._emit(True, doc)

    def _emit(self, ok: bool, payload: object) -> None:
        try:
            self.signals.finished.emit(self.kind, ok, payload)
        except RuntimeError:
            # The window (and with it this signal) can be gone if the user closed
            # the tool while a request was still in flight -- drop the result
            # instead of printing a traceback at exit.
            pass


class TunerWindow(QMainWindow):
    def __init__(self, backend: str):
        super().__init__()
        self.backend = backend.rstrip("/")
        self.setWindowTitle("路线线宽调节")
        self.resize(520, 430)
        self.setStyleSheet(STYLE)

        self._pool = QThreadPool.globalInstance()
        self._workers: list[_Worker] = []
        self._post_inflight = False
        self._poll_inflight = False
        self._session_inflight = False
        self._pending_post: dict | None = None
        self._dragging = 0
        self._syncing = False
        self._connected = False
        self._route_doc: dict | None = None
        self._session_doc: dict | None = None

        self._build_ui()

        self._debounce = QTimer(self)
        self._debounce.setSingleShot(True)
        self._debounce.setInterval(DEBOUNCE_MS)
        self._debounce.timeout.connect(self._send_post)

        self._poll = QTimer(self)
        self._poll.setInterval(POLL_INTERVAL_MS)
        self._poll.timeout.connect(self._poll_once)
        self._poll.start()

        self._poll_once()

    # -- construction -----------------------------------------------------
    def _build_ui(self) -> None:
        root = QWidget()
        outer = QVBoxLayout(root)
        outer.setContentsMargins(12, 10, 12, 10)
        outer.setSpacing(8)

        title = QLabel("路线线宽调节")
        title.setObjectName("title")
        outer.addWidget(title)

        card = QFrame()
        card.setObjectName("card")
        info = QGridLayout(card)
        info.setContentsMargins(10, 8, 10, 8)
        info.setHorizontalSpacing(10)
        info.setVerticalSpacing(3)
        info.setColumnStretch(1, 1)

        self.dot = QLabel("●")
        self.dot.setStyleSheet("color: #c0504d;")
        self.conn = QLabel("未连接")
        self.conn.setObjectName("hint")
        info.addWidget(QLabel("后端"), 0, 0)
        info.addWidget(QLabel(self.backend), 0, 1)
        info.addWidget(self.dot, 0, 2)
        info.addWidget(self.conn, 0, 3)

        self.session_label = QLabel("—")
        info.addWidget(QLabel("会话"), 1, 0)
        info.addWidget(self.session_label, 1, 1, 1, 3)

        self.lane_label = QLabel("—")
        info.addWidget(QLabel("车道宽"), 2, 0)
        info.addWidget(self.lane_label, 2, 1, 1, 3)
        outer.addWidget(card)

        # -- mode ---------------------------------------------------------
        mode_row = QHBoxLayout()
        mode_row.setSpacing(14)
        mode_row.addWidget(QLabel("模式"))
        self.rb_pixels = QRadioButton("屏幕像素")
        self.rb_ratio = QRadioButton("车道比例")
        self.rb_pixels.setChecked(True)
        self._mode_group = QButtonGroup(self)
        self._mode_group.addButton(self.rb_pixels, 0)
        self._mode_group.addButton(self.rb_ratio, 1)
        mode_row.addWidget(self.rb_pixels)
        mode_row.addWidget(self.rb_ratio)
        mode_row.addStretch(1)
        outer.addLayout(mode_row)
        self.rb_pixels.toggled.connect(self._on_mode_changed)

        # -- sliders ------------------------------------------------------
        sliders = QGridLayout()
        sliders.setHorizontalSpacing(10)
        sliders.setVerticalSpacing(6)
        sliders.setColumnStretch(1, 1)

        self.follow_slider, self.follow_value = self._add_slider(
            sliders, 0, "跟随视角", PX_MIN, PX_MAX)
        self.overview_slider, self.overview_value = self._add_slider(
            sliders, 1, "俯瞰视角", PX_MIN, PX_MAX)
        self.ratio_slider, self.ratio_value = self._add_slider(
            sliders, 2, "车道比例", RATIO_MIN, RATIO_MAX)
        outer.addLayout(sliders)

        # -- derived ------------------------------------------------------
        outer.addWidget(self._separator("折算"))
        derived = QGridLayout()
        derived.setHorizontalSpacing(12)
        derived.setVerticalSpacing(2)
        derived.setColumnStretch(3, 1)
        # one cell per number so nothing can be clipped by the window edge
        self.derived_m: list[QLabel] = []
        self.derived_pct: list[QLabel] = []
        self.derived_px: list[QLabel] = []
        for row, name in enumerate(("跟随", "俯瞰")):
            derived.addWidget(QLabel(name), row, 0)
            thick = QLabel("—")
            thick.setObjectName("value")
            thick.setMinimumWidth(56)
            pct = QLabel("—")
            pct.setObjectName("hint")
            pct.setMinimumWidth(92)
            screen = QLabel("—")
            screen.setObjectName("hint")
            screen.setMinimumWidth(84)
            derived.addWidget(thick, row, 1)
            derived.addWidget(pct, row, 2)
            derived.addWidget(screen, row, 3)
            self.derived_m.append(thick)
            self.derived_pct.append(pct)
            self.derived_px.append(screen)
        outer.addLayout(derived)

        outer.addStretch(1)
        outer.addWidget(self._separator(""))

        buttons = QHBoxLayout()
        self.reset_btn = QPushButton("恢复默认")
        self.copy_btn = QPushButton("复制常量")
        self.reset_btn.clicked.connect(self._on_reset)
        self.copy_btn.clicked.connect(self._on_copy)
        buttons.addStretch(1)
        buttons.addWidget(self.reset_btn)
        buttons.addWidget(self.copy_btn)
        outer.addLayout(buttons)

        self.setCentralWidget(root)

    def _add_slider(self, grid: QGridLayout, row: int, name: str,
                    minimum: int, maximum: int) -> tuple[QSlider, QLabel]:
        label = QLabel(name)
        slider = QSlider(Qt.Horizontal)
        slider.setRange(minimum, maximum)
        slider.setSingleStep(1)
        slider.setPageStep(max(1, (maximum - minimum) // 20))
        value = QLabel("—")
        value.setObjectName("value")
        value.setMinimumWidth(66)
        value.setAlignment(Qt.AlignRight | Qt.AlignVCenter)
        grid.addWidget(label, row, 0)
        grid.addWidget(slider, row, 1)
        grid.addWidget(value, row, 2)
        slider.valueChanged.connect(self._on_slider_moved)
        slider.sliderPressed.connect(self._on_slider_pressed)
        slider.sliderReleased.connect(self._on_slider_released)
        return slider, value

    def _separator(self, text: str) -> QWidget:
        line = QFrame()
        line.setFrameShape(QFrame.HLine)
        line.setStyleSheet("color: #34373d;")
        if not text:
            return line
        row = QWidget()
        layout = QHBoxLayout(row)
        layout.setContentsMargins(0, 2, 0, 0)
        layout.setSpacing(8)
        caption = QLabel(text)
        caption.setObjectName("sect")
        layout.addWidget(caption)
        layout.addWidget(line, 1)
        return row

    # -- unit conversion --------------------------------------------------
    @staticmethod
    def _px_from_tick(tick: int) -> float:
        return tick / PX_STEP

    @staticmethod
    def _ratio_from_tick(tick: int) -> float:
        return tick / RATIO_STEP

    def _current_mode(self) -> str:
        return "pixels" if self.rb_pixels.isChecked() else "lane_ratio"

    def _current_body(self) -> dict:
        return {
            "mode": self._current_mode(),
            "follow_px": round(self._px_from_tick(self.follow_slider.value()), 2),
            "overview_px": round(self._px_from_tick(self.overview_slider.value()), 2),
            "lane_ratio": round(self._ratio_from_tick(self.ratio_slider.value()), 3),
        }

    # -- request plumbing -------------------------------------------------
    def _start(self, kind: str, path: str, payload: dict | None) -> None:
        worker = _Worker(kind, f"{self.backend}{path}", payload)
        worker.signals.finished.connect(self._on_result)
        self._workers.append(worker)
        self._pool.start(worker)

    def _poll_once(self) -> None:
        if not self._poll_inflight:
            self._poll_inflight = True
            self._start("poll", "/route/width", None)
        if not self._session_inflight:
            self._session_inflight = True
            self._start("session", "/sessions/current", None)

    def _send_post(self) -> None:
        if not self._connected:
            return
        if self._post_inflight:
            # Coalesce: the newest slider values win, one request at a time.
            self._pending_post = self._current_body()
            return
        self._post_inflight = True
        self._start("post", "/route/width", self._current_body())

    # -- results ----------------------------------------------------------
    def _on_result(self, kind: str, ok: bool, payload: object) -> None:
        if kind == "post":
            self._post_inflight = False
        elif kind == "poll":
            self._poll_inflight = False
        else:
            self._session_inflight = False

        if not ok:
            status = getattr(payload, "status", None)
            message = str(payload)
            if status is not None and 400 <= status < 500:
                # The backend is up; this one setting was rejected. Keep the
                # controls live so the operator can correct the value.
                self.conn.setText(f"请求被拒绝：{message}")
            else:
                self._set_connected(False, message)
            if kind == "post":
                self._pending_post = None
            return

        doc = payload if isinstance(payload, dict) else {}
        self._set_connected(True, "")
        if kind == "session":
            self._session_doc = doc
            self._refresh_header()
            return
        self._route_doc = doc
        self._refresh_header()
        busy = self._user_busy()
        if not busy:
            self._apply_route_doc(doc, sync_sliders=True)
        else:
            self._apply_route_doc(doc, sync_sliders=False)
        if kind == "post" and self._pending_post is not None:
            self._pending_post = None
            # A slider moved while this request was in flight.
            self._send_post()

    def _user_busy(self) -> bool:
        """True while the operator is mid-gesture or a request is on its way."""
        return bool(self._dragging or self._post_inflight
                    or self._debounce.isActive() or self._pending_post is not None)

    def _refresh_header(self) -> None:
        session_doc = self._session_doc or {}
        route_doc = self._route_doc or {}
        state = session_doc.get("state")
        session_id = session_doc.get("id") or route_doc.get("active_session")
        if session_id and state and state != "none":
            self.session_label.setText(f"{session_id}  {state}")
        elif session_id:
            self.session_label.setText(str(session_id))
        else:
            self.session_label.setText("无活动会话")

        lane = route_doc.get("lane_width_m")
        if not isinstance(lane, (int, float)):
            lane = (session_doc.get("route") or {}).get("lane_width_m")
        self.lane_label.setText(f"{lane:.2f} m" if isinstance(lane, (int, float))
                                else "—")

    def _apply_route_doc(self, doc: dict, *, sync_sliders: bool) -> None:
        if sync_sliders:
            self._sync_from_doc(doc)
        mode = str(doc.get("mode") or "pixels")
        self._sync_mode_buttons(mode)
        self._apply_mode_enabled(mode)
        self._show_derived(doc)
        self._update_value_labels()

    def _sync_from_doc(self, doc: dict) -> None:
        self._syncing = True
        try:
            follow = float(doc.get("follow_px") or 26.0)
            overview = float(doc.get("overview_px") or 12.0)
            ratio = float(doc.get("lane_ratio") or 0.10)
            self.follow_slider.setValue(int(round(follow * PX_STEP)))
            self.overview_slider.setValue(int(round(overview * PX_STEP)))
            self.ratio_slider.setValue(int(round(ratio * RATIO_STEP)))
        finally:
            self._syncing = False

    def _sync_mode_buttons(self, mode: str) -> None:
        if mode == "lane_ratio" and not self.rb_ratio.isChecked():
            self.rb_pixels.blockSignals(True)
            self.rb_ratio.setChecked(True)
            self.rb_pixels.blockSignals(False)
        elif mode == "pixels" and not self.rb_pixels.isChecked():
            self.rb_ratio.blockSignals(True)
            self.rb_pixels.setChecked(True)
            self.rb_ratio.blockSignals(False)

    def _show_derived(self, doc: dict) -> None:
        derived = doc.get("derived") or {}
        rows = (
            ("follow_m", "follow_lane_pct", "follow_px_on_screen"),
            ("overview_m", "overview_lane_pct", "overview_px_on_screen"),
        )
        for index, (m_key, p_key, q_key) in enumerate(rows):
            metres = derived.get(m_key)
            percent = derived.get(p_key)
            screen = derived.get(q_key)
            self.derived_m[index].setText(
                "—" if metres is None else f"{metres:.2f} m")
            self.derived_pct[index].setText(
                "—" if percent is None else f"占车道 {percent:.1f}%")
            self.derived_px[index].setText(
                "—" if screen is None else f"屏幕 {screen:.1f} px")

    def _set_connected(self, connected: bool, reason: str) -> None:
        self._connected = connected
        self.dot.setStyleSheet("color: #7fd1c7;" if connected else "color: #c0504d;")
        if connected:
            self.conn.setText("已连接")
        else:
            self.conn.setText(f"未连接：{reason}" if reason else "未连接")
        for widget in (self.follow_slider, self.overview_slider, self.ratio_slider,
                       self.rb_pixels, self.rb_ratio, self.reset_btn, self.copy_btn):
            widget.setEnabled(connected)
        if connected:
            self._apply_mode_enabled(self._current_mode())

    def _apply_mode_enabled(self, mode: str) -> None:
        pixels = mode != "lane_ratio"
        if self._connected:
            self.follow_slider.setEnabled(pixels)
            self.overview_slider.setEnabled(pixels)
            self.ratio_slider.setEnabled(not pixels)

    # -- interaction ------------------------------------------------------
    def _update_value_labels(self) -> None:
        self.follow_value.setText(
            f"{self._px_from_tick(self.follow_slider.value()):.1f} px")
        self.overview_value.setText(
            f"{self._px_from_tick(self.overview_slider.value()):.1f} px")
        self.ratio_value.setText(
            f"{self._ratio_from_tick(self.ratio_slider.value()) * 100.0:.1f} %")

    def _on_slider_pressed(self) -> None:
        self._dragging += 1

    def _on_slider_released(self) -> None:
        self._dragging = max(0, self._dragging - 1)

    def _on_slider_moved(self, _value: int) -> None:
        self._update_value_labels()
        if self._syncing or not self._connected:
            return
        self._debounce.start()

    def _on_mode_changed(self) -> None:
        mode = self._current_mode()
        self._apply_mode_enabled(mode)
        if self._syncing or not self._connected:
            return
        self._debounce.start()

    def _on_reset(self) -> None:
        if not self._connected:
            return
        self._debounce.stop()
        self._syncing = True
        try:
            self.rb_pixels.setChecked(True)
            self.follow_slider.setValue(int(round(26.0 * PX_STEP)))
            self.overview_slider.setValue(int(round(12.0 * PX_STEP)))
            self.ratio_slider.setValue(int(round(0.10 * RATIO_STEP)))
        finally:
            self._syncing = False
        self._apply_mode_enabled("pixels")
        self._update_value_labels()
        body = {"mode": "pixels", "follow_px": 26.0,
                "overview_px": 12.0, "lane_ratio": 0.10}
        if self._post_inflight:
            self._pending_post = body
            return
        self._post_inflight = True
        self._start("post", "/route/width", body)

    def _on_copy(self) -> None:
        """Put a paste-ready Python constant block on the clipboard."""
        mode = self._current_mode()
        follow = self._px_from_tick(self.follow_slider.value())
        overview = self._px_from_tick(self.overview_slider.value())
        ratio = self._ratio_from_tick(self.ratio_slider.value())
        lines: list[str] = []
        if mode == "lane_ratio":
            lines.append("# 模式: lane_ratio（与相机距离无关）")
            lines.append(f"ROUTE_LANE_RATIO = {ratio:.2f}")
        lines.append(f"ROUTE_LINE_PIXELS = {follow:.1f}")
        lines.append(f"ROUTE_OVERVIEW_LINE_PIXELS = {overview:.1f}")
        QApplication.clipboard().setText("\n".join(lines) + "\n")
        self.copy_btn.setText("已复制")
        QTimer.singleShot(1200, lambda: self.copy_btn.setText("复制常量"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="路线线宽实时调节工具")
    parser.add_argument("--backend", default=DEFAULT_BACKEND,
                        help=f"后端地址（默认 {DEFAULT_BACKEND}）")
    args = parser.parse_args(argv)

    app = QApplication(sys.argv[:1])
    window = TunerWindow(args.backend)
    window.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
