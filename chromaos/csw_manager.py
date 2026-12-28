#!/usr/bin/env python3
"""适用于 ChromaOS 的 Windows 子系统 (ChromaOS Subsystem for Windows / CSW) 图形管理中心."""
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

os.environ.setdefault("QT_QPA_PLATFORM", "wayland")

from PyQt6.QtCore import (
    QEasingCurve,
    QPointF,
    QRectF,
    QSize,
    Qt,
    QThread,
    QTimer,
    QVariantAnimation,
    pyqtSignal,
)
from PyQt6.QtGui import (
    QBrush,
    QColor,
    QCursor,
    QFont,
    QLinearGradient,
    QPainter,
    QPainterPath,
    QPen,
    QRadialGradient,
)
from PyQt6.QtWidgets import (
    QApplication,
    QComboBox,
    QFileDialog,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QProgressBar,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QStackedWidget,
    QTextEdit,
    QVBoxLayout,
    QWidget,
)

CSW_LIB = pathlib.Path(os.environ.get("CSW_LIB", "/usr/libexec/chromaos-windows"))
if not (CSW_LIB / "csw-kernel").exists():
    CSW_LIB = pathlib.Path(__file__).resolve().parent

DATA_DIR = pathlib.Path(os.environ.get("CSW_DATA", pathlib.Path.home() / ".local/share/chromaos-windows"))
CFG_PATH = DATA_DIR / "config.json"

# Official Microsoft Windows 11 26H2 (build 26300.10251) ARM64 ESD URLs & SHA-256
# (zero Microsoft files shipped in CSW)
MS_IMAGES = {
    "zh-CN": (
        "简体中文 · Windows 11 26H2 ARM64 (6.66 GB)",
        "http://dl.delivery.mp.microsoft.com/filestreamingservice/files/46ffa33a-ee7f-4ca7-83c8-1505e8816c76/"
        "26300.10251.261209-2346.26h2_ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_zh-cn.esd",
        "b67c917daca0104ec1c01e35048f569026539d7f4ed082997d9200b7b055a795",
        "win11_arm64_zh-cn.esd",
    ),
    "en-US": (
        "English · Windows 11 26H2 ARM64 (6.44 GB)",
        "http://dl.delivery.mp.microsoft.com/filestreamingservice/files/a59019b7-e04b-4a43-8182-4b30dbd9e1f2/"
        "26300.10251.261209-2346.26h2_ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_en-us.esd",
        "72a1aa95966f4b077f97a048dcdbdc09166a9bb0b8a43effd384f3976783c77a",
        "win11_arm64_en-us.esd",
    ),
}

QUICK_APPS = [
    ("Microsoft Edge", "原生 ARM64 浏览器 · ChromaVK 加速", "globe", "#0EA5E9", r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"),
    ("任务管理器", "实时查看 CPU、内存与 Adreno GPU 0", "taskmgr", "#38BDF8", r"C:\Windows\System32\Taskmgr.exe"),
    ("设备管理器", "硬件 PnP 树与驱动信息", "devmgmt", "#A78BFA", r"C:\Windows\System32\mmc.exe", r"C:\Windows\System32\devmgmt.msc"),
    ("文件资源管理器", "浏览 C: 与宿主机 D: 目录", "explorer", "#FBBF24", r"C:\Windows\explorer.exe"),
    ("PowerShell", "Windows 现代命令行环境", "terminal", "#60A5FA", r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe"),
    ("命令提示符", "经典 cmd.exe 控制台", "cmd", "#94A3B8", r"C:\Windows\System32\cmd.exe"),
    ("注册表编辑器", "查看与调整系统注册表", "settings", "#34D399", r"C:\Windows\regedit.exe"),
    ("控制面板", "传统 Windows 系统设置", "overview", "#F472B6", r"C:\Windows\System32\control.exe"),
]


# ---------------------------------------------------------------------------
# Hardware telemetry helpers (live Linux sysfs, zero overhead)
# ---------------------------------------------------------------------------
def detect_hardware_names() -> tuple[str, str]:
    soc = "ARM64 Processor"
    gpu = "ChromaVK Vulkan GPU"
    try:
        raw = pathlib.Path("/proc/device-tree/compatible").read_bytes()
        compat = raw.replace(b"\x00", b" ").decode("utf-8", "ignore").lower()
        if "sm8750" in compat or "qcom,sun" in compat:
            soc = "Snapdragon 8 Elite (Oryon)"
            gpu = "Adreno 830 · ChromaVK"
        elif "qcom," in compat:
            soc = "Qualcomm Snapdragon ARM64"
            gpu = "Adreno GPU · ChromaVK"
    except Exception:
        pass
    return soc, gpu


def find_gpu_thermal_path() -> pathlib.Path | None:
    base = pathlib.Path("/sys/class/thermal")
    if not base.is_dir():
        return None
    for z in sorted(base.glob("thermal_zone*")):
        try:
            t = (z / "type").read_text().strip().lower()
            if "gpuss0" in t or t.startswith("gpu"):
                return z / "temp"
        except Exception:
            continue
    return None


def read_gpu_live(thermal_path: pathlib.Path | None) -> tuple[int | None, float | None]:
    mhz = None
    temp_c = None
    try:
        hz = int(pathlib.Path("/sys/class/devfreq/3d00000.gpu/cur_freq").read_text().strip())
        if hz > 0:
            mhz = hz // 1_000_000
    except Exception:
        pass
    if thermal_path is not None:
        try:
            mc = int(thermal_path.read_text().strip())
            if mc > 0:
                temp_c = mc / 1000.0
        except Exception:
            pass
    return mhz, temp_c


def read_mem_gb() -> tuple[float, float]:
    total_kb = avail_kb = 0
    try:
        for line in pathlib.Path("/proc/meminfo").read_text().splitlines():
            if line.startswith("MemTotal:"):
                total_kb = int(line.split()[1])
            elif line.startswith("MemAvailable:"):
                avail_kb = int(line.split()[1])
    except Exception:
        pass
    total = total_kb / (1024 * 1024)
    used = max(0.0, (total_kb - avail_kb) / (1024 * 1024))
    return used, total


# ---------------------------------------------------------------------------
# Custom Crisp Vector Widgets (QPainter — zero external icon dependencies)
# ---------------------------------------------------------------------------
class BrandLogoWidget(QWidget):
    """ChromaOS × Windows 11 glowing four-pane emblem."""

    def __init__(self, size: int = 40, parent=None):
        super().__init__(parent)
        self.setFixedSize(size, size)

    def paintEvent(self, _ev):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        s = float(min(self.width(), self.height()))

        # Outer soft rounded badge
        bg = QLinearGradient(0, 0, s, s)
        bg.setColorAt(0.0, QColor("#2563EB"))
        bg.setColorAt(0.55, QColor("#1D4ED8"))
        bg.setColorAt(1.0, QColor("#06B6D4"))
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(bg)
        p.drawRoundedRect(QRectF(0.5, 0.5, s - 1.0, s - 1.0), s * 0.26, s * 0.26)

        # Subtle inner glass highlight
        p.setPen(QPen(QColor(255, 255, 255, 55), 1.0))
        p.setBrush(Qt.BrushStyle.NoBrush)
        p.drawRoundedRect(QRectF(1.0, 1.0, s - 2.0, s - 2.0), s * 0.24, s * 0.24)

        # 2x2 rounded window panes
        pad = s * 0.23
        gap = s * 0.08
        cell = (s - pad * 2 - gap) / 2.0
        r = cell * 0.22
        panes = [
            (pad, pad, 245),
            (pad + cell + gap, pad, 215),
            (pad, pad + cell + gap, 215),
            (pad + cell + gap, pad + cell + gap, 245),
        ]
        p.setPen(Qt.PenStyle.NoPen)
        for x, y, alpha in panes:
            p.setBrush(QColor(255, 255, 255, alpha))
            p.drawRoundedRect(QRectF(x, y, cell, cell), r, r)


class VectorIconWidget(QWidget):
    """Crisp 2px stroke vector icon painted with QPainter for any HiDPI scale."""

    def __init__(self, kind: str, color: str = "#93A7C7", size: int = 20, parent=None):
        super().__init__(parent)
        self._kind = kind
        self._color = QColor(color)
        self.setFixedSize(size, size)

    def set_color(self, color: str):
        self._color = QColor(color)
        self.update()

    def paintEvent(self, _ev):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        w, h = float(self.width()), float(self.height())
        u = min(w, h) / 24.0
        pen = QPen(self._color, max(1.5, 1.85 * u), Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap, Qt.PenJoinStyle.RoundJoin)
        p.setPen(pen)
        p.setBrush(Qt.BrushStyle.NoBrush)

        k = self._kind
        if k == "overview":
            p.drawRoundedRect(QRectF(3 * u, 3 * u, 7.5 * u, 7.5 * u), 2 * u, 2 * u)
            p.drawRoundedRect(QRectF(13.5 * u, 3 * u, 7.5 * u, 7.5 * u), 2 * u, 2 * u)
            p.drawRoundedRect(QRectF(3 * u, 13.5 * u, 7.5 * u, 7.5 * u), 2 * u, 2 * u)
            p.drawRoundedRect(QRectF(13.5 * u, 13.5 * u, 7.5 * u, 7.5 * u), 2 * u, 2 * u)
        elif k == "apps":
            for cx in (6, 12, 18):
                for cy in (6, 12, 18):
                    p.setBrush(self._color)
                    p.drawEllipse(QPointF(cx * u, cy * u), 1.6 * u, 1.6 * u)
        elif k == "settings":
            p.drawLine(QPointF(4 * u, 7 * u), QPointF(20 * u, 7 * u))
            p.drawLine(QPointF(4 * u, 17 * u), QPointF(20 * u, 17 * u))
            p.setBrush(QColor("#151C2A"))
            p.drawEllipse(QPointF(9 * u, 7 * u), 2.8 * u, 2.8 * u)
            p.drawEllipse(QPointF(15 * u, 17 * u), 2.8 * u, 2.8 * u)
        elif k == "system":
            p.drawRoundedRect(QRectF(3 * u, 4 * u, 18 * u, 12 * u), 2.5 * u, 2.5 * u)
            p.drawLine(QPointF(8 * u, 20 * u), QPointF(16 * u, 20 * u))
            p.drawLine(QPointF(12 * u, 16 * u), QPointF(12 * u, 20 * u))
        elif k == "gpu":
            p.drawRoundedRect(QRectF(5 * u, 5 * u, 14 * u, 14 * u), 2.5 * u, 2.5 * u)
            p.drawRoundedRect(QRectF(9 * u, 9 * u, 6 * u, 6 * u), 1.2 * u, 1.2 * u)
            for off in (8.5, 12, 15.5):
                p.drawLine(QPointF(off * u, 2.5 * u), QPointF(off * u, 5 * u))
                p.drawLine(QPointF(off * u, 19 * u), QPointF(off * u, 21.5 * u))
                p.drawLine(QPointF(2.5 * u, off * u), QPointF(5 * u, off * u))
                p.drawLine(QPointF(19 * u, off * u), QPointF(21.5 * u, off * u))
        elif k == "taskmgr":
            p.drawRoundedRect(QRectF(3 * u, 4 * u, 18 * u, 16 * u), 2.5 * u, 2.5 * u)
            path = QPainterPath(QPointF(5.5 * u, 14 * u))
            path.lineTo(9 * u, 14 * u)
            path.lineTo(11 * u, 8.5 * u)
            path.lineTo(13.5 * u, 16 * u)
            path.lineTo(15.5 * u, 12 * u)
            path.lineTo(18.5 * u, 12 * u)
            p.drawPath(path)
        elif k == "devmgmt":
            p.drawRoundedRect(QRectF(4 * u, 4 * u, 16 * u, 16 * u), 2.5 * u, 2.5 * u)
            p.drawLine(QPointF(8 * u, 9 * u), QPointF(16 * u, 9 * u))
            p.drawLine(QPointF(8 * u, 13 * u), QPointF(13 * u, 13 * u))
            p.drawEllipse(QPointF(15.5 * u, 15.5 * u), 1.6 * u, 1.6 * u)
        elif k == "explorer":
            path = QPainterPath(QPointF(3 * u, 7 * u))
            path.lineTo(9.5 * u, 7 * u)
            path.lineTo(11.5 * u, 9 * u)
            path.lineTo(21 * u, 9 * u)
            path.lineTo(21 * u, 19 * u)
            path.lineTo(3 * u, 19 * u)
            path.closeSubpath()
            p.drawPath(path)
        elif k in ("terminal", "cmd"):
            p.drawRoundedRect(QRectF(3 * u, 4 * u, 18 * u, 16 * u), 2.5 * u, 2.5 * u)
            p.drawLine(QPointF(7 * u, 9.5 * u), QPointF(10.5 * u, 12 * u))
            p.drawLine(QPointF(10.5 * u, 12 * u), QPointF(7 * u, 14.5 * u))
            p.drawLine(QPointF(12.5 * u, 14.5 * u), QPointF(16.5 * u, 14.5 * u))
        elif k == "disk":
            p.drawRoundedRect(QRectF(4 * u, 5 * u, 16 * u, 14 * u), 3 * u, 3 * u)
            p.drawLine(QPointF(4 * u, 14 * u), QPointF(20 * u, 14 * u))
            p.drawEllipse(QPointF(16.5 * u, 16.5 * u), 0.9 * u, 0.9 * u)
        elif k == "download":
            p.drawLine(QPointF(12 * u, 4 * u), QPointF(12 * u, 15 * u))
            p.drawLine(QPointF(8 * u, 11.5 * u), QPointF(12 * u, 15.5 * u))
            p.drawLine(QPointF(16 * u, 11.5 * u), QPointF(12 * u, 15.5 * u))
            p.drawLine(QPointF(5 * u, 19.5 * u), QPointF(19 * u, 19.5 * u))
        elif k == "globe":
            p.drawEllipse(QPointF(12 * u, 12 * u), 8.2 * u, 8.2 * u)
            p.drawEllipse(QPointF(12 * u, 12 * u), 3.6 * u, 8.2 * u)
            p.drawLine(QPointF(4.2 * u, 12 * u), QPointF(19.8 * u, 12 * u))
        elif k == "doc":
            p.drawRoundedRect(QRectF(5 * u, 3 * u, 14 * u, 18 * u), 2 * u, 2 * u)
            p.drawLine(QPointF(8.5 * u, 8.5 * u), QPointF(15.5 * u, 8.5 * u))
            p.drawLine(QPointF(8.5 * u, 12.5 * u), QPointF(15.5 * u, 12.5 * u))
            p.drawLine(QPointF(8.5 * u, 16.5 * u), QPointF(12.5 * u, 16.5 * u))
        else:
            p.drawEllipse(QPointF(12 * u, 12 * u), 7 * u, 7 * u)


class ToggleSwitch(QWidget):
    """Animated Fluent/macOS-style pill toggle switch."""

    toggled = pyqtSignal(bool)

    def __init__(self, checked: bool = True, parent=None):
        super().__init__(parent)
        self._checked = checked
        self._pos = 1.0 if checked else 0.0
        self.setFixedSize(48, 26)
        self.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        self._anim = QVariantAnimation(self)
        self._anim.setDuration(170)
        self._anim.setEasingCurve(QEasingCurve.Type.OutCubic)
        self._anim.valueChanged.connect(self._on_anim)

    def _on_anim(self, val):
        self._pos = float(val)
        self.update()

    def isChecked(self) -> bool:
        return self._checked

    def setChecked(self, state: bool, animate: bool = True):
        state = bool(state)
        if state == self._checked:
            return
        self._checked = state
        if animate:
            self._anim.stop()
            self._anim.setStartValue(self._pos)
            self._anim.setEndValue(1.0 if state else 0.0)
            self._anim.start()
        else:
            self._pos = 1.0 if state else 0.0
            self.update()
        self.toggled.emit(self._checked)

    def mouseReleaseEvent(self, ev):
        if ev.button() == Qt.MouseButton.LeftButton:
            self.setChecked(not self._checked, animate=True)

    def paintEvent(self, _ev):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        w, h = float(self.width()), float(self.height())
        r = h / 2.0

        # Interpolate track color
        off_c = QColor("#28354C")
        on_c = QColor("#2563EB")
        t = self._pos
        tr = int(off_c.red() + (on_c.red() - off_c.red()) * t)
        tg = int(off_c.green() + (on_c.green() - off_c.green()) * t)
        tb = int(off_c.blue() + (on_c.blue() - off_c.blue()) * t)

        p.setPen(QPen(QColor("#3B82F6") if self._checked else QColor("#3B4D6B"), 1.0))
        p.setBrush(QColor(tr, tg, tb))
        p.drawRoundedRect(QRectF(0.5, 0.5, w - 1.0, h - 1.0), r, r)

        # Thumb
        margin = 3.5
        d = h - margin * 2
        x = margin + (w - margin * 2 - d) * t
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(QColor("#FFFFFF"))
        p.drawEllipse(QRectF(x, margin, d, d))


class HeroBanner(QFrame):
    """Top hero card with subtle radial Aurora glow."""

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setObjectName("heroBanner")

    def paintEvent(self, ev):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        rect = QRectF(0.5, 0.5, self.width() - 1.0, self.height() - 1.0)
        path = QPainterPath()
        path.addRoundedRect(rect, 18, 18)
        p.setClipPath(path)

        # Base dark gradient
        base = QLinearGradient(0, 0, self.width(), self.height())
        base.setColorAt(0.0, QColor("#152036"))
        base.setColorAt(0.55, QColor("#11192B"))
        base.setColorAt(1.0, QColor("#0E1524"))
        p.fillRect(rect, base)

        # Soft blue-cyan radial aura
        g1 = QRadialGradient(QPointF(self.width() * 0.14, self.height() * 0.12), self.width() * 0.55)
        g1.setColorAt(0.0, QColor(59, 130, 246, 56))
        g1.setColorAt(1.0, QColor(59, 130, 246, 0))
        p.fillRect(rect, g1)

        g2 = QRadialGradient(QPointF(self.width() * 0.88, self.height() * 0.85), self.width() * 0.45)
        g2.setColorAt(0.0, QColor(6, 182, 212, 42))
        g2.setColorAt(1.0, QColor(6, 182, 212, 0))
        p.fillRect(rect, g2)

        p.setClipping(False)
        p.setPen(QPen(QColor(147, 197, 253, 45), 1.0))
        p.setBrush(Qt.BrushStyle.NoBrush)
        p.drawRoundedRect(rect, 18, 18)


class NavButton(QFrame):
    """Sidebar navigation item with active accent pill."""

    clicked = pyqtSignal()

    def __init__(self, icon_kind: str, label: str, parent=None):
        super().__init__(parent)
        self._active = False
        self.setObjectName("navItem")
        self.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        self.setFixedHeight(44)

        lay = QHBoxLayout(self)
        lay.setContentsMargins(10, 0, 12, 0)
        lay.setSpacing(11)

        self._pill = QFrame()
        self._pill.setFixedSize(3, 18)
        self._pill.setObjectName("navPill")
        lay.addWidget(self._pill)

        self._icon = VectorIconWidget(icon_kind, "#8EA3C4", 18)
        lay.addWidget(self._icon)

        self._lbl = QLabel(label)
        self._lbl.setObjectName("navLabel")
        lay.addWidget(self._lbl)
        lay.addStretch()
        self.set_active(False)

    def set_active(self, active: bool):
        self._active = active
        self.setProperty("active", active)
        self._pill.setVisible(active)
        self._icon.set_color("#60A5FA" if active else "#8599B8")
        self._lbl.setStyleSheet("color: #FFFFFF; font-weight: 600;" if active else "color: #9FB1CC; font-weight: 500;")
        self.style().unpolish(self)
        self.style().polish(self)

    def mouseReleaseEvent(self, ev):
        if ev.button() == Qt.MouseButton.LeftButton:
            self.clicked.emit()


def hex_rgba(hex_color: str, alpha: float) -> str:
    c = QColor(hex_color)
    return f"rgba({c.red()}, {c.green()}, {c.blue()}, {alpha:.2f})"


class MetricCard(QFrame):
    """Telemetry KPI card with colored dot, main value, subtitle, and optional slim bar."""

    def __init__(self, title: str, icon_kind: str, accent: str, show_bar: bool = False, parent=None):
        super().__init__(parent)
        self.setObjectName("card")
        lay = QVBoxLayout(self)
        lay.setContentsMargins(15, 12, 15, 12)
        lay.setSpacing(5)

        top = QHBoxLayout()
        top.setSpacing(8)
        ic_box = QFrame()
        ic_box.setFixedSize(28, 28)
        ic_box.setStyleSheet(
            f"background: {hex_rgba(accent, 0.14)}; border: 1px solid {hex_rgba(accent, 0.30)}; border-radius: 8px;"
        )
        ic_lay = QHBoxLayout(ic_box)
        ic_lay.setContentsMargins(5, 5, 5, 5)
        ic_lay.addWidget(VectorIconWidget(icon_kind, accent, 16))
        top.addWidget(ic_box)

        lbl_t = QLabel(title)
        lbl_t.setObjectName("metricTitle")
        top.addWidget(lbl_t)
        top.addStretch()

        self.dot = QLabel("●")
        self.dot.setStyleSheet(f"color: {accent}; font-size: 10px;")
        top.addWidget(self.dot)
        lay.addLayout(top)

        self.val = QLabel("检测中…")
        self.val.setObjectName("metricVal")
        lay.addWidget(self.val)

        self.sub = QLabel("")
        self.sub.setObjectName("metricSub")
        self.sub.setWordWrap(True)
        lay.addWidget(self.sub)

        self.bar = None
        if show_bar:
            self.bar = QProgressBar()
            self.bar.setObjectName("miniBar")
            self.bar.setTextVisible(False)
            self.bar.setFixedHeight(5)
            self.bar.setRange(0, 100)
            self.bar.setValue(0)
            lay.addWidget(self.bar)

    def set_data(self, value: str, subtitle: str, state: str = "ok", percent: int | None = None):
        self.val.setText(value)
        self.sub.setText(subtitle)
        col = {"ok": "#34D399", "warn": "#FBBF24", "info": "#38BDF8", "err": "#F87171"}.get(state, "#38BDF8")
        self.dot.setStyleSheet(f"color: {col}; font-size: 10px;")
        if self.bar is not None and percent is not None:
            self.bar.setValue(max(0, min(100, percent)))


class AppTile(QFrame):
    """Clickable Windows app launcher card."""

    clicked = pyqtSignal()

    def __init__(self, title: str, desc: str, icon_kind: str, accent: str, parent=None):
        super().__init__(parent)
        self.setObjectName("appTile")
        self.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        lay = QHBoxLayout(self)
        lay.setContentsMargins(14, 12, 14, 12)
        lay.setSpacing(12)

        ic_box = QFrame()
        ic_box.setFixedSize(38, 38)
        ic_box.setStyleSheet(
            f"background: {hex_rgba(accent, 0.14)}; border: 1px solid {hex_rgba(accent, 0.28)}; border-radius: 10px;"
        )
        ic_lay = QHBoxLayout(ic_box)
        ic_lay.setContentsMargins(9, 9, 9, 9)
        ic_lay.addWidget(VectorIconWidget(icon_kind, accent, 20))
        lay.addWidget(ic_box)

        col = QVBoxLayout()
        col.setSpacing(2)
        t = QLabel(title)
        t.setObjectName("tileTitle")
        d = QLabel(desc)
        d.setObjectName("tileSub")
        col.addWidget(t)
        col.addWidget(d)
        lay.addLayout(col, 1)

        arr = QLabel("›")
        arr.setStyleSheet("color: #64748B; font-size: 18px; font-weight: 600;")
        lay.addWidget(arr)

    def mouseReleaseEvent(self, ev):
        if ev.button() == Qt.MouseButton.LeftButton:
            self.clicked.emit()


class SegmentedPicker(QFrame):
    """Modern pill-style segmented button group."""

    changed = pyqtSignal(object)

    def __init__(self, items: list[tuple[object, str]], parent=None):
        super().__init__(parent)
        self.setObjectName("segmentBox")
        self._buttons: list[tuple[object, QPushButton]] = []
        self._value = items[0][0] if items else None

        lay = QHBoxLayout(self)
        lay.setContentsMargins(4, 4, 4, 4)
        lay.setSpacing(4)
        for val, text in items:
            btn = QPushButton(text)
            btn.setObjectName("segBtn")
            btn.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
            btn.setCheckable(True)
            btn.clicked.connect(lambda _checked=False, v=val: self.set_value(v))
            lay.addWidget(btn)
            self._buttons.append((val, btn))
        if items:
            self.set_value(items[0][0], emit=False)

    def value(self):
        return self._value

    def set_value(self, val, emit: bool = True):
        self._value = val
        for v, btn in self._buttons:
            btn.setChecked(v == val)
        if emit:
            self.changed.emit(val)


# ---------------------------------------------------------------------------
# Background Workers (Non-blocking UI!)
# ---------------------------------------------------------------------------
class GpuProbeWorker(QThread):
    probed = pyqtSignal(bool, str, str)

    def run(self):
        gpu_bin = CSW_LIB / "csw-gpu"
        if not gpu_bin.exists():
            self.probed.emit(False, "未构建 csw-gpu", "未找到 /usr/libexec/chromaos-windows/csw-gpu")
            return
        try:
            r = subprocess.run([str(gpu_bin), "--probe"], capture_output=True, text=True, timeout=12)
            lines = [x.strip() for x in (r.stdout + "\n" + r.stderr).splitlines() if x.strip()]
            ok = r.returncode == 0 and any(x == "ok" for x in lines)
            detail = " | ".join(lines[-4:]) if lines else "无输出"
            self.probed.emit(ok, "硬件加速就绪" if ok else "WARP 软渲染回退", detail)
        except Exception as e:
            self.probed.emit(False, "探测异常", str(e))


class SetupWorker(QThread):
    log_line = pyqtSignal(str)
    progress = pyqtSignal(int, str)
    finished_ok = pyqtSignal(bool, str)

    def __init__(self, image_path: str, root_dir: pathlib.Path, download_url: str = "", expected_sha256: str = ""):
        super().__init__()
        self.image_path = image_path
        self.root_dir = root_dir
        self.download_url = download_url
        self.expected_sha256 = expected_sha256

    def run(self):
        try:
            self.root_dir.parent.mkdir(parents=True, exist_ok=True)
            img = pathlib.Path(self.image_path)
            if self.download_url:
                self.progress.emit(2, "正在从微软官方服务器下载 Windows 11 26H2 ARM64 ESD…")
                self.log_line.emit(f"[下载] 开始下载 Windows 11 26H2 ARM64 ESD\n{self.download_url}")
                proc = subprocess.Popen(
                    ["curl", "-fL", "--retry", "5", "-C", "-", "-A", "ChromaOS", "--progress-bar", "-o", str(img), self.download_url],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                )
                pct_re = re.compile(r"(\d+(?:\.\d+)?)%")
                for raw in proc.stdout:
                    line = raw.strip()
                    if not line:
                        continue
                    m = pct_re.findall(line)
                    if m:
                        pct = int(float(m[-1]) * 0.55)
                        self.progress.emit(max(2, min(55, pct)), f"正在下载微软官方镜像… {m[-1]}%")
                    else:
                        self.log_line.emit(line)
                if proc.wait() != 0:
                    self.finished_ok.emit(False, "下载微软 Windows 11 ARM64 镜像失败，请检查网络连接。")
                    return

                if self.expected_sha256:
                    self.progress.emit(58, "正在校验 SHA-256 完整性…")
                    self.log_line.emit("[校验] 正在校验 SHA-256 完整性…")
                    h = hashlib.sha256()
                    total = img.stat().st_size or 1
                    done = 0
                    with img.open("rb") as fh:
                        for chunk in iter(lambda: fh.read(4 * 1024 * 1024), b""):
                            h.update(chunk)
                            done += len(chunk)
                            self.progress.emit(58 + int(done / total * 12), f"正在校验 SHA-256… {done * 100 // total}%")
                    got = h.hexdigest().lower()
                    if got != self.expected_sha256.lower():
                        self.finished_ok.emit(False, f"SHA-256 校验失败: {got}")
                        return
                    self.log_line.emit(f"[校验] SHA-256 通过: {got[:16]}…")

            setup_bin = str(CSW_LIB / "csw-setup")
            self.progress.emit(72, "正在解析 Windows 11 镜像版本索引…")
            self.log_line.emit(f"[解析] 扫描镜像版本列表: {img}")
            lst = subprocess.check_output([setup_bin, "list", str(img)], text=True)
            idx = "1"
            for row in lst.splitlines():
                cols = row.split("\t")
                if len(cols) >= 7 and cols[1] == "Professional" and cols[4] == "12" and cols[6] == "Client":
                    idx = cols[0]
                    break

            self.progress.emit(78, f"正在多线程解压 Windows 11 Pro ARM64 (index={idx})…")
            self.log_line.emit(f"[安装] 解压 Windows 11 Pro ARM64 (index={idx}) -> {self.root_dir}")
            p = subprocess.Popen([setup_bin, "install", str(img), idx, str(self.root_dir)],
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            for line in p.stdout:
                txt = line.rstrip()
                if txt:
                    self.log_line.emit(txt)
            if p.wait() != 0:
                self.finished_ok.emit(False, "csw-setup 解压安装失败，请查看日志。")
                return

            self.progress.emit(95, "正在注入 ChromaOS 图形与音频驱动组件…")
            guest_dir = CSW_LIB / "guest"
            sys32 = self.root_dir / "Windows" / "System32"
            if guest_dir.is_dir() and sys32.is_dir():
                for name in ("pntd3d.dll", "pntd3d64.dll", "pntaudio.dll", "pntaudio64.dll", "pntvk.dll", "pntvk64.dll", "pntshell.exe"):
                    src = guest_dir / name
                    if src.exists():
                        shutil.copy2(src, sys32 / name)
                        self.log_line.emit(f"[注入] 已部署 ChromaOS 组件: {name}")
            syswow = self.root_dir / "Windows" / "SysWOW64"
            if guest_dir.is_dir() and syswow.is_dir():
                for src_name, dst_name in (("pntd3d32.dll", "pntd3d.dll"), ("pntaudio32.dll", "pntaudio.dll"), ("pntvk32.dll", "pntvk.dll")):
                    src = guest_dir / src_name
                    if src.exists():
                        shutil.copy2(src, syswow / dst_name)
                        self.log_line.emit(f"[注入] 已部署 32 位 WOW64 组件: {dst_name}")

            self.progress.emit(100, "Windows 11 ARM64 子系统安装完成！")
            self.finished_ok.emit(True, "Windows 11 ARM64 子系统安装完成！现在可以立即启动桌面。")
        except Exception as e:
            self.finished_ok.emit(False, f"安装异常: {e}")


# ---------------------------------------------------------------------------
# Modern Fluent × ChromaOS Stylesheet
# ---------------------------------------------------------------------------
STYLE_QSS = """
* {
    font-family: "Noto Sans CJK SC", "Adwaita Sans", "Noto Sans", sans-serif;
}
QMainWindow, QWidget#rootWidget {
    background: #0A0E17;
    color: #E6EDF7;
}
QFrame#sidebar {
    background: #0E1420;
    border-right: 1px solid #1C2639;
}
QScrollArea, QWidget#pageContainer {
    background: transparent;
    border: none;
}
QFrame#navItem {
    background: transparent;
    border-radius: 10px;
}
QFrame#navItem:hover {
    background: rgba(148, 163, 184, 0.08);
}
QFrame#navItem[active="true"] {
    background: rgba(59, 130, 246, 0.14);
    border: 1px solid rgba(59, 130, 246, 0.28);
}
QFrame#navPill {
    background: #3B82F6;
    border-radius: 1px;
}
QLabel#brandTitle {
    font-size: 15px;
    font-weight: 700;
    color: #F8FAFC;
}
QLabel#brandSub {
    font-size: 11px;
    color: #7D93B5;
}
QLabel#sectionHeader {
    font-size: 13px;
    font-weight: 700;
    color: #93A7C7;
    letter-spacing: 0.5px;
}
QLabel#pageTitle {
    font-size: 22px;
    font-weight: 700;
    color: #FFFFFF;
}
QLabel#pageSub {
    font-size: 12px;
    color: #8EA3C4;
}
QLabel#heroTitle {
    font-size: 22px;
    font-weight: 700;
    color: #FFFFFF;
}
QLabel#heroSub {
    font-size: 12px;
    color: #A8BCD9;
}
QLabel#heroBadge {
    background: rgba(59, 130, 246, 0.18);
    color: #93C5FD;
    border: 1px solid rgba(96, 165, 250, 0.32);
    border-radius: 9px;
    padding: 3px 10px;
    font-size: 11px;
    font-weight: 600;
}
QFrame#card {
    background: #131A29;
    border: 1px solid #202B40;
    border-radius: 14px;
}
QFrame#appTile {
    background: #131A29;
    border: 1px solid #202B40;
    border-radius: 13px;
}
QFrame#appTile:hover {
    background: #182236;
    border: 1px solid #35507A;
}
QLabel#metricTitle {
    font-size: 12px;
    font-weight: 600;
    color: #8EA3C4;
}
QLabel#metricVal {
    font-size: 17px;
    font-weight: 700;
    color: #F8FAFC;
}
QLabel#metricSub {
    font-size: 11px;
    color: #7B90B0;
}
QLabel#tileTitle {
    font-size: 13px;
    font-weight: 600;
    color: #F1F5F9;
}
QLabel#tileSub {
    font-size: 11px;
    color: #7D92B2;
}
QLabel#settingTitle {
    font-size: 13px;
    font-weight: 600;
    color: #F1F5F9;
}
QLabel#settingDesc {
    font-size: 11px;
    color: #7D92B2;
}
QLabel#kbd {
    background: #1C263B;
    color: #CBD5E1;
    border: 1px solid #314261;
    border-radius: 6px;
    padding: 2px 7px;
    font-size: 11px;
    font-weight: 600;
}
QFrame#tipBar {
    background: rgba(30, 41, 59, 0.45);
    border: 1px solid #1E293B;
    border-radius: 12px;
}
QFrame#statusPill {
    background: #131B2B;
    border: 1px solid #222F46;
    border-radius: 12px;
}
QFrame#segmentBox {
    background: #0C111C;
    border: 1px solid #222F46;
    border-radius: 10px;
}
QPushButton#segBtn {
    background: transparent;
    color: #93A7C7;
    border: none;
    border-radius: 7px;
    padding: 6px 12px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#segBtn:hover {
    color: #E2E8F0;
    background: rgba(148, 163, 184, 0.08);
}
QPushButton#segBtn:checked {
    background: #2563EB;
    color: #FFFFFF;
}
QPushButton {
    background: #1B2538;
    color: #E2E8F0;
    border: 1px solid #2C3B57;
    border-radius: 10px;
    padding: 9px 16px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton:hover {
    background: #24314A;
    border-color: #3D5278;
}
QPushButton:pressed {
    background: #172030;
}
QPushButton#primary {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #0EA5E9);
    border: 1px solid #60A5FA;
    color: #FFFFFF;
    padding: 11px 22px;
    font-size: 13px;
    font-weight: 700;
    border-radius: 11px;
}
QPushButton#primary:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #1D4ED8, stop:1 #0284C7);
}
QPushButton#primary:pressed {
    background: #1E40AF;
}
QPushButton#ghost {
    background: rgba(255, 255, 255, 0.06);
    border: 1px solid rgba(255, 255, 255, 0.14);
    color: #F1F5F9;
    padding: 11px 16px;
    border-radius: 11px;
}
QPushButton#ghost:hover {
    background: rgba(255, 255, 255, 0.12);
    border-color: rgba(255, 255, 255, 0.24);
}
QPushButton#subtle {
    background: transparent;
    border: 1px solid #243149;
    color: #93A7C7;
    padding: 6px 12px;
    border-radius: 8px;
    font-size: 11px;
}
QPushButton#subtle:hover {
    background: #1A2436;
    color: #FFFFFF;
}
QLineEdit, QComboBox {
    background: #0C111C;
    color: #F1F5F9;
    border: 1px solid #25334C;
    border-radius: 9px;
    padding: 8px 12px;
    font-size: 12px;
}
QLineEdit:focus, QComboBox:focus {
    border-color: #3B82F6;
}
QComboBox::drop-down {
    border: none;
    width: 26px;
}
QComboBox QAbstractItemView {
    background: #131B2B;
    color: #F1F5F9;
    border: 1px solid #2D3D5A;
    selection-background-color: #2563EB;
    outline: none;
    padding: 4px;
}
QTextEdit#logView {
    background: #090D14;
    color: #CBD5E1;
    border: 1px solid #1E293B;
    border-radius: 12px;
    padding: 10px;
}
QProgressBar#miniBar {
    background: #1E293B;
    border: none;
    border-radius: 2px;
}
QProgressBar#miniBar::chunk {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #3B82F6, stop:1 #06B6D4);
    border-radius: 2px;
}
QProgressBar#setupBar {
    background: #0C111C;
    border: 1px solid #222F46;
    border-radius: 6px;
    height: 10px;
}
QProgressBar#setupBar::chunk {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #2563EB, stop:1 #06B6D4);
    border-radius: 5px;
}
QScrollBar:vertical {
    background: transparent;
    width: 6px;
    margin: 4px 0;
}
QScrollBar::handle:vertical {
    background: #28354C;
    border-radius: 3px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover {
    background: #3B4E70;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0;
}
"""


# ---------------------------------------------------------------------------
# Main Window
# ---------------------------------------------------------------------------
class CswManagerWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("适用于 ChromaOS 的 Windows 子系统")
        self.resize(1060, 720)
        self.setMinimumSize(820, 560)

        self.cfg = self._load_cfg()
        self.soc_name, self.gpu_name = detect_hardware_names()
        self.thermal_path = find_gpu_thermal_path()
        self.gpu_probe_ok: bool | None = None
        self.gpu_probe_status = "正在探测 ChromaVK…"
        self.probe_worker: GpuProbeWorker | None = None
        self.setup_worker: SetupWorker | None = None

        self._build_ui()
        self._trigger_gpu_probe()
        self._refresh_live_metrics()

        self._timer = QTimer(self)
        self._timer.setInterval(2000)
        self._timer.timeout.connect(self._refresh_live_metrics)
        self._timer.start()

    # -- config --
    def _load_cfg(self):
        default = {
            "rootfs": str(DATA_DIR / "rootfs"),
            "dpi": 192,
            "gpu_accel": True,
            "res": "1600x1068",
        }
        try:
            if CFG_PATH.exists():
                default.update(json.loads(CFG_PATH.read_text()))
        except Exception:
            pass
        return default

    def _save_cfg(self):
        DATA_DIR.mkdir(parents=True, exist_ok=True)
        self.cfg["rootfs"] = self.edt_root.text().strip() or str(DATA_DIR / "rootfs")
        self.cfg["dpi"] = int(self.seg_dpi.value())
        self.cfg["gpu_accel"] = self.tgl_gpu.isChecked()
        self.cfg["res"] = self.cmb_res.currentData() or self.cmb_res.currentText().split()[0]
        CFG_PATH.write_text(json.dumps(self.cfg, indent=2, ensure_ascii=False))

    # -- UI layout --
    def _build_ui(self):
        root = QWidget()
        root.setObjectName("rootWidget")
        main_row = QHBoxLayout(root)
        main_row.setContentsMargins(0, 0, 0, 0)
        main_row.setSpacing(0)

        # ---- Left Sidebar ----
        sidebar = QFrame()
        sidebar.setObjectName("sidebar")
        sidebar.setFixedWidth(226)
        sb = QVBoxLayout(sidebar)
        sb.setContentsMargins(16, 20, 16, 16)
        sb.setSpacing(6)

        brand_row = QHBoxLayout()
        brand_row.setSpacing(12)
        brand_row.addWidget(BrandLogoWidget(38))
        bcol = QVBoxLayout()
        bcol.setSpacing(1)
        bt = QLabel("Windows 子系统")
        bt.setObjectName("brandTitle")
        bs = QLabel("ChromaOS · CSW")
        bs.setObjectName("brandSub")
        bcol.addWidget(bt)
        bcol.addWidget(bs)
        brand_row.addLayout(bcol, 1)
        sb.addLayout(brand_row)
        sb.addSpacing(18)

        self.nav_buttons: list[NavButton] = []
        for idx, (icon, label) in enumerate([
            ("overview", "概览与启动"),
            ("apps", "快捷应用"),
            ("settings", "显示与性能"),
            ("system", "镜像与日志"),
        ]):
            nb = NavButton(icon, label)
            nb.clicked.connect(lambda i=idx: self._switch_page(i))
            sb.addWidget(nb)
            self.nav_buttons.append(nb)

        sb.addStretch()

        # Bottom status pill
        pill = QFrame()
        pill.setObjectName("statusPill")
        pl = QVBoxLayout(pill)
        pl.setContentsMargins(12, 10, 12, 10)
        pl.setSpacing(6)

        srow = QHBoxLayout()
        self.sb_dot = QLabel("●")
        self.sb_dot.setStyleSheet("color: #38BDF8; font-size: 10px;")
        self.sb_status = QLabel("检测环境中…")
        self.sb_status.setStyleSheet("font-size: 12px; font-weight: 600; color: #E2E8F0;")
        srow.addWidget(self.sb_dot)
        srow.addWidget(self.sb_status, 1)
        pl.addLayout(srow)

        self.sb_detail = QLabel("ARM64 · x64 · x86 (WOW64)")
        self.sb_detail.setStyleSheet("font-size: 11px; color: #7B90B0;")
        pl.addWidget(self.sb_detail)

        btn_reprobe = QPushButton("刷新硬件状态")
        btn_reprobe.setObjectName("subtle")
        btn_reprobe.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_reprobe.clicked.connect(self._on_manual_refresh)
        pl.addWidget(btn_reprobe)
        sb.addWidget(pill)

        main_row.addWidget(sidebar)

        # ---- Right Stacked Content ----
        self.stack = QStackedWidget()
        self.stack.addWidget(self._wrap_scroll(self._build_overview_page()))
        self.stack.addWidget(self._wrap_scroll(self._build_apps_page()))
        self.stack.addWidget(self._wrap_scroll(self._build_settings_page()))
        self.stack.addWidget(self._wrap_scroll(self._build_system_page()))
        main_row.addWidget(self.stack, 1)

        self.setCentralWidget(root)
        self._switch_page(0)

    def _wrap_scroll(self, widget: QWidget) -> QScrollArea:
        sc = QScrollArea()
        sc.setWidgetResizable(True)
        sc.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        sc.setWidget(widget)
        return sc

    def _switch_page(self, idx: int):
        self.stack.setCurrentIndex(idx)
        for i, nb in enumerate(self.nav_buttons):
            nb.set_active(i == idx)

    # -- Page 0: Overview & Launch --
    def _build_overview_page(self) -> QWidget:
        page = QWidget()
        page.setObjectName("pageContainer")
        lay = QVBoxLayout(page)
        lay.setContentsMargins(26, 20, 26, 18)
        lay.setSpacing(14)

        # Hero banner
        hero = HeroBanner()
        hl = QHBoxLayout(hero)
        hl.setContentsMargins(22, 18, 22, 18)
        hl.setSpacing(18)

        hl.addWidget(BrandLogoWidget(54), 0, Qt.AlignmentFlag.AlignTop)

        hcol = QVBoxLayout()
        hcol.setSpacing(6)
        badge_row = QHBoxLayout()
        b1 = QLabel("Windows 11 ARM64 · 原生直跑")
        b1.setObjectName("heroBadge")
        b2 = QLabel("ChromaVK Vulkan 1.4")
        b2.setObjectName("heroBadge")
        badge_row.addWidget(b1)
        badge_row.addWidget(b2)
        badge_row.addStretch()
        hcol.addLayout(badge_row)

        ht = QLabel("适用于 ChromaOS 的 Windows 子系统")
        ht.setObjectName("heroTitle")
        hs = QLabel(f"{self.soc_name} · {self.gpu_name} · 零虚拟机直通 PipeWire 音频与无缝窗口")
        hs.setObjectName("heroSub")
        hs.setWordWrap(True)
        hcol.addWidget(ht)
        hcol.addWidget(hs)
        hl.addLayout(hcol, 1)

        cta_col = QVBoxLayout()
        cta_col.setSpacing(8)
        cta_col.setAlignment(Qt.AlignmentFlag.AlignVCenter)
        self.btn_launch_desktop = QPushButton("▶  启动 Windows 11 桌面")
        self.btn_launch_desktop.setObjectName("primary")
        self.btn_launch_desktop.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        self.btn_launch_desktop.setMinimumWidth(196)
        self.btn_launch_desktop.clicked.connect(self._launch_desktop)

        btn_run_exe = QPushButton("运行指定 .exe 程序")
        btn_run_exe.setObjectName("ghost")
        btn_run_exe.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_run_exe.clicked.connect(self._launch_exe)

        cta_col.addWidget(self.btn_launch_desktop)
        cta_col.addWidget(btn_run_exe)
        hl.addLayout(cta_col)
        lay.addWidget(hero)

        # Telemetry KPI grid (2x2)
        sec1 = QLabel("实时硬件与子系统状态")
        sec1.setObjectName("sectionHeader")
        lay.addWidget(sec1)

        grid = QGridLayout()
        grid.setSpacing(12)
        self.mc_gpu = MetricCard("图形加速引擎", "gpu", "#38BDF8")
        self.mc_win = MetricCard("Windows 11 镜像", "system", "#34D399")
        self.mc_mem = MetricCard("内核与系统内存", "taskmgr", "#A78BFA", show_bar=True)
        self.mc_disk = MetricCard("目标存储空间", "disk", "#FBBF24", show_bar=True)
        grid.addWidget(self.mc_gpu, 0, 0)
        grid.addWidget(self.mc_win, 0, 1)
        grid.addWidget(self.mc_mem, 1, 0)
        grid.addWidget(self.mc_disk, 1, 1)
        lay.addLayout(grid)

        # Quick launch row (top 4)
        qhdr = QHBoxLayout()
        sec2 = QLabel("常用 Windows 工具直达")
        sec2.setObjectName("sectionHeader")
        qhdr.addWidget(sec2)
        qhdr.addStretch()
        btn_more = QPushButton("查看全部 ›")
        btn_more.setObjectName("subtle")
        btn_more.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_more.clicked.connect(lambda: self._switch_page(1))
        qhdr.addWidget(btn_more)
        lay.addLayout(qhdr)

        qgrid = QGridLayout()
        qgrid.setSpacing(12)
        for i, app in enumerate(QUICK_APPS[:4]):
            title, desc, ic, col = app[0], app[1], app[2], app[3]
            cmd_args = list(app[4:])
            tile = AppTile(title, desc, ic, col)
            tile.clicked.connect(lambda args=cmd_args, t=title: self._launch_builtin(t, args))
            qgrid.addWidget(tile, i // 2, i % 2)
        lay.addLayout(qgrid)

        # Shortcut tip bar
        tip = QFrame()
        tip.setObjectName("tipBar")
        tl = QHBoxLayout(tip)
        tl.setContentsMargins(14, 10, 14, 10)
        tl.setSpacing(8)
        k1 = QLabel("Ctrl + Alt + P")
        k1.setObjectName("kbd")
        t1 = QLabel("弹出任意 Windows 应用为原生 KDE Wayland 独立窗口")
        t1.setStyleSheet("font-size: 11px; color: #94A3B8;")
        k2 = QLabel("D:\\")
        k2.setObjectName("kbd")
        t2 = QLabel("自动映射宿主机主目录")
        t2.setStyleSheet("font-size: 11px; color: #94A3B8;")
        tl.addWidget(k1)
        tl.addWidget(t1)
        tl.addSpacing(10)
        tl.addWidget(k2)
        tl.addWidget(t2)
        tl.addStretch()
        lay.addWidget(tip)

        lay.addStretch()
        return page

    # -- Page 1: Quick Apps --
    def _build_apps_page(self) -> QWidget:
        page = QWidget()
        page.setObjectName("pageContainer")
        lay = QVBoxLayout(page)
        lay.setContentsMargins(28, 24, 28, 24)
        lay.setSpacing(16)

        top = QHBoxLayout()
        col = QVBoxLayout()
        col.setSpacing(3)
        pt = QLabel("快捷应用启动")
        pt.setObjectName("pageTitle")
        ps = QLabel("无需先进入完整桌面，直接以独立图形会话运行 Windows 11 系统工具或任意 64 位程序")
        ps.setObjectName("pageSub")
        col.addWidget(pt)
        col.addWidget(ps)
        top.addLayout(col, 1)

        btn_pick = QPushButton("选择 .exe / .msi 运行")
        btn_pick.setObjectName("primary")
        btn_pick.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_pick.clicked.connect(self._launch_exe)
        top.addWidget(btn_pick)
        lay.addLayout(top)

        grid = QGridLayout()
        grid.setSpacing(12)
        for i, app in enumerate(QUICK_APPS):
            title, desc, ic, col_hex = app[0], app[1], app[2], app[3]
            cmd_args = list(app[4:])
            tile = AppTile(title, desc, ic, col_hex)
            tile.clicked.connect(lambda args=cmd_args, t=title: self._launch_builtin(t, args))
            grid.addWidget(tile, i // 2, i % 2)
        lay.addLayout(grid)

        lay.addStretch()
        return page

    # -- Page 2: Display & Performance Settings --
    def _build_settings_page(self) -> QWidget:
        page = QWidget()
        page.setObjectName("pageContainer")
        lay = QVBoxLayout(page)
        lay.setContentsMargins(28, 24, 28, 24)
        lay.setSpacing(14)

        pt = QLabel("显示与性能")
        pt.setObjectName("pageTitle")
        ps = QLabel("所有调整会自动保存，并在下次启动 Windows 11 会话时生效")
        ps.setObjectName("pageSub")
        lay.addWidget(pt)
        lay.addWidget(ps)

        # Row 1: GPU Accel Toggle
        self.tgl_gpu = ToggleSwitch(bool(self.cfg["gpu_accel"]))
        self.tgl_gpu.toggled.connect(lambda _v: self._save_cfg())
        lay.addWidget(self._make_setting_card(
            "gpu", "#38BDF8",
            "ChromaVK GPU 硬件加速",
            f"使用 {self.gpu_name} (Vulkan 1.4) 加速 Direct3D 10/11、Direct2D 与桌面合成；关闭后回退至 WARP 软渲染",
            self.tgl_gpu,
        ))

        # Row 2: Resolution
        self.cmb_res = QComboBox()
        self.cmb_res.setMinimumWidth(200)
        for val, lbl in [
            ("1600x1068", "1600 × 1068  (推荐 · 平板黄金比例)"),
            ("1920x1280", "1920 × 1280  (高清 3:2)"),
            ("2400x1600", "2400 × 1600  (原生高分)"),
            ("1280x800", "1280 × 800   (性能优先)"),
        ]:
            self.cmb_res.addItem(lbl, val)
        ri = self.cmb_res.findData(self.cfg["res"])
        if ri >= 0:
            self.cmb_res.setCurrentIndex(ri)
        self.cmb_res.currentIndexChanged.connect(lambda _i: self._save_cfg())
        lay.addWidget(self._make_setting_card(
            "system", "#60A5FA",
            "初始桌面分辨率",
            "启动 Windows 11 桌面窗口时的初始逻辑画布尺寸（运行期间可自由拖拽缩放）",
            self.cmb_res,
        ))

        # Row 3: DPI Scaling
        self.seg_dpi = SegmentedPicker([
            (96, "100%"),
            (144, "150%"),
            (192, "200% 推荐"),
            (240, "250%"),
        ])
        self.seg_dpi.set_value(self.cfg["dpi"], emit=False)
        self.seg_dpi.changed.connect(lambda _v: self._save_cfg())
        lay.addWidget(self._make_setting_card(
            "overview", "#A78BFA",
            "界面高分屏缩放 (DPI)",
            "调整 Windows 桌面字体、图标与任务栏缩放倍率，200% (192 DPI) 最适合高分平板触控",
            self.seg_dpi,
        ))

        # Row 4: Rootfs path
        root_card = QFrame()
        root_card.setObjectName("card")
        rl = QVBoxLayout(root_card)
        rl.setContentsMargins(18, 16, 18, 16)
        rl.setSpacing(10)
        rt = QLabel("子系统根目录 (C:\\)")
        rt.setObjectName("settingTitle")
        rd = QLabel("Windows 11 ARM64 系统文件、注册表与安装的应用均存放在此目录；宿主机主目录自动映射为 D:\\")
        rd.setObjectName("settingDesc")
        rd.setWordWrap(True)
        rl.addWidget(rt)
        rl.addWidget(rd)

        prow = QHBoxLayout()
        prow.setSpacing(10)
        self.edt_root = QLineEdit(self.cfg["rootfs"])
        self.edt_root.editingFinished.connect(self._on_root_edited)
        btn_pick = QPushButton("更改目录")
        btn_pick.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_pick.clicked.connect(self._pick_root)
        btn_open_home = QPushButton("打开 D:\\ 共享目录")
        btn_open_home.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_open_home.clicked.connect(lambda: subprocess.Popen(["xdg-open", str(pathlib.Path.home())]))
        prow.addWidget(self.edt_root, 1)
        prow.addWidget(btn_pick)
        prow.addWidget(btn_open_home)
        rl.addLayout(prow)
        lay.addWidget(root_card)

        lay.addStretch()
        return page

    def _make_setting_card(self, icon_kind: str, accent: str, title: str, desc: str, control: QWidget) -> QFrame:
        card = QFrame()
        card.setObjectName("card")
        row = QHBoxLayout(card)
        row.setContentsMargins(18, 15, 18, 15)
        row.setSpacing(14)

        ic_box = QFrame()
        ic_box.setFixedSize(36, 36)
        ic_box.setStyleSheet(
            f"background: {hex_rgba(accent, 0.14)}; border: 1px solid {hex_rgba(accent, 0.28)}; border-radius: 10px;"
        )
        ic_lay = QHBoxLayout(ic_box)
        ic_lay.setContentsMargins(8, 8, 8, 8)
        ic_lay.addWidget(VectorIconWidget(icon_kind, accent, 18))
        row.addWidget(ic_box)

        col = QVBoxLayout()
        col.setSpacing(2)
        t = QLabel(title)
        t.setObjectName("settingTitle")
        d = QLabel(desc)
        d.setObjectName("settingDesc")
        d.setWordWrap(True)
        col.addWidget(t)
        col.addWidget(d)
        row.addLayout(col, 1)
        row.addWidget(control)
        return card

    # -- Page 3: System Image & Logs --
    def _build_system_page(self) -> QWidget:
        page = QWidget()
        page.setObjectName("pageContainer")
        lay = QVBoxLayout(page)
        lay.setContentsMargins(28, 24, 28, 24)
        lay.setSpacing(14)

        pt = QLabel("镜像管理与运行日志")
        pt.setObjectName("pageTitle")
        ps = QLabel("支持直接从微软官方分发服务器下载并校验 Windows 11 26H2 ARM64，或导入本地镜像文件")
        ps.setObjectName("pageSub")
        lay.addWidget(pt)
        lay.addWidget(ps)

        # Two installation cards side-by-side
        cards_row = QHBoxLayout()
        cards_row.setSpacing(12)

        # Online Microsoft ESD card
        c_dl = QFrame()
        c_dl.setObjectName("card")
        dl = QVBoxLayout(c_dl)
        dl.setContentsMargins(18, 16, 18, 16)
        dl.setSpacing(10)
        dl_t = QLabel("在线获取微软官方 Windows 11 ARM64")
        dl_t.setObjectName("settingTitle")
        dl_d = QLabel("直连微软服务器下载 26H2 官方原版 ESD 并自动完成 SHA-256 校验与多线程解压部署。")
        dl_d.setObjectName("settingDesc")
        dl_d.setWordWrap(True)
        dl.addWidget(dl_t)
        dl.addWidget(dl_d)

        self.seg_lang = SegmentedPicker([("zh-CN", "简体中文 (6.66 GB)"), ("en-US", "English (6.44 GB)")])
        dl.addWidget(self.seg_lang)

        self.btn_dl = QPushButton("下载并安装官方镜像")
        self.btn_dl.setObjectName("primary")
        self.btn_dl.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        self.btn_dl.clicked.connect(self._download_ms)
        dl.addWidget(self.btn_dl)
        cards_row.addWidget(c_dl, 1)

        # Local import card
        c_loc = QFrame()
        c_loc.setObjectName("card")
        ll = QVBoxLayout(c_loc)
        ll.setContentsMargins(18, 16, 18, 16)
        ll.setSpacing(10)
        lt = QLabel("导入本地 Windows 11 镜像")
        lt.setObjectName("settingTitle")
        ld = QLabel("已有本地 Windows 11 ARM64 .esd、.wim 或 .iso 文件？直接选择文件即可离线部署到子系统目录。")
        ld.setObjectName("settingDesc")
        ld.setWordWrap(True)
        ll.addWidget(lt)
        ll.addWidget(ld)
        ll.addStretch()

        self.btn_import = QPushButton("选择本地 ISO / ESD / WIM")
        self.btn_import.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        self.btn_import.clicked.connect(self._import_local)
        ll.addWidget(self.btn_import)
        cards_row.addWidget(c_loc, 1)

        lay.addLayout(cards_row)

        # Active setup progress card (hidden while idle)
        self.progress_card = QFrame()
        self.progress_card.setObjectName("card")
        pl = QVBoxLayout(self.progress_card)
        pl.setContentsMargins(18, 14, 18, 14)
        pl.setSpacing(8)
        self.lbl_prog = QLabel("准备就绪")
        self.lbl_prog.setObjectName("settingTitle")
        self.bar_setup = QProgressBar()
        self.bar_setup.setObjectName("setupBar")
        self.bar_setup.setTextVisible(False)
        self.bar_setup.setRange(0, 100)
        pl.addWidget(self.lbl_prog)
        pl.addWidget(self.bar_setup)
        self.progress_card.setVisible(False)
        lay.addWidget(self.progress_card)

        # Log panel header
        lh = QHBoxLayout()
        lt_log = QLabel("诊断与安装日志")
        lt_log.setObjectName("sectionHeader")
        lh.addWidget(lt_log)
        lh.addStretch()

        btn_copy = QPushButton("复制日志")
        btn_copy.setObjectName("subtle")
        btn_copy.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_copy.clicked.connect(self._copy_log)

        btn_clear = QPushButton("清空")
        btn_clear.setObjectName("subtle")
        btn_clear.setCursor(QCursor(Qt.CursorShape.PointingHandCursor))
        btn_clear.clicked.connect(lambda: self.txt_log.clear())

        lh.addWidget(btn_copy)
        lh.addWidget(btn_clear)
        lay.addLayout(lh)

        self.txt_log = QTextEdit()
        self.txt_log.setObjectName("logView")
        self.txt_log.setReadOnly(True)
        self.txt_log.setMinimumHeight(210)
        self.txt_log.setFont(QFont("Adwaita Mono", 9))
        lay.addWidget(self.txt_log, 1)

        return page

    # -- Logging & Status --
    def _append_log(self, msg: str):
        self.txt_log.append(msg)

    def _copy_log(self):
        QApplication.clipboard().setText(self.txt_log.toPlainText())
        self._append_log("[提示] 已将当前日志复制到系统剪贴板。")

    def _trigger_gpu_probe(self):
        if self.probe_worker and self.probe_worker.isRunning():
            return
        self.probe_worker = GpuProbeWorker()
        self.probe_worker.probed.connect(self._on_gpu_probed)
        self.probe_worker.start()

    def _on_gpu_probed(self, ok: bool, status: str, detail: str):
        self.gpu_probe_ok = ok
        self.gpu_probe_status = status
        self._append_log(f"[GPU 探测] {status} · {detail}")
        self._refresh_live_metrics()

    def _on_manual_refresh(self):
        self._trigger_gpu_probe()
        self._refresh_live_metrics()

    def _refresh_live_metrics(self):
        # 1. GPU card
        mhz, temp_c = read_gpu_live(self.thermal_path)
        live_parts = []
        if mhz is not None:
            live_parts.append(f"{mhz} MHz")
        if temp_c is not None:
            live_parts.append(f"{temp_c:.0f} °C")
        live_str = " · ".join(live_parts) if live_parts else "Vulkan 1.4 管线"
        gpu_val = self.gpu_name.split(" · ")[0]
        gpu_state = "ok" if self.gpu_probe_ok else ("info" if self.gpu_probe_ok is None else "warn")
        self.mc_gpu.set_data(gpu_val, f"{self.gpu_probe_status} · {live_str}", gpu_state)

        # 2. Windows image card
        rf = pathlib.Path(self.edt_root.text().strip() or self.cfg["rootfs"])
        has_win = (rf / "Windows" / "System32" / "ntdll.dll").exists()
        if has_win:
            self.mc_win.set_data("Windows 11 已就绪", f"C:\\ → {rf}", "ok")
        else:
            self.mc_win.set_data("尚未安装镜像", "前往「镜像与日志」在线下载或导入 ESD", "warn")

        # 3. Kernel & Memory card
        ps = os.sysconf("SC_PAGE_SIZE")
        used_gb, total_gb = read_mem_gb()
        mem_pct = int((used_gb / total_gb) * 100) if total_gb > 0 else 0
        self.mc_mem.set_data(
            f"{used_gb:.1f} / {total_gb:.1f} GB",
            f"页大小 {ps // 1024} KB · ARM64 / x64 / x86",
            "ok" if ps == 4096 else "warn",
            mem_pct,
        )

        # 4. Storage card
        target_disk = rf if rf.exists() else pathlib.Path.home()
        du = shutil.disk_usage(target_disk)
        free_gb = du.free / (1024 ** 3)
        tot_gb = du.total / (1024 ** 3)
        used_pct = int(((du.total - du.free) / du.total) * 100) if du.total else 0
        self.mc_disk.set_data(
            f"可用 {free_gb:.1f} GB",
            f"总容量 {tot_gb:.0f} GB · 已用 {used_pct}%",
            "ok" if free_gb >= 6.0 else "warn",
            used_pct,
        )

        # Sidebar bottom status pill
        if has_win and self.gpu_probe_ok:
            self.sb_dot.setStyleSheet("color: #34D399; font-size: 10px;")
            self.sb_status.setText("子系统已就绪")
            self.sb_detail.setText(f"{gpu_val} · {self.cfg['res']}")
        elif has_win:
            self.sb_dot.setStyleSheet("color: #38BDF8; font-size: 10px;")
            self.sb_status.setText("Windows 11 就绪")
            self.sb_detail.setText(self.gpu_probe_status)
        else:
            self.sb_dot.setStyleSheet("color: #FBBF24; font-size: 10px;")
            self.sb_status.setText("等待安装 Windows 镜像")
            self.sb_detail.setText("点击左侧「镜像与日志」安装")

    # -- Actions --
    def _on_root_edited(self):
        self._save_cfg()
        self._refresh_live_metrics()

    def _pick_root(self):
        d = QFileDialog.getExistingDirectory(self, "选择 Windows 子系统目录", self.edt_root.text())
        if d:
            self.edt_root.setText(d)
            self._save_cfg()
            self._refresh_live_metrics()

    def _make_env(self):
        self._save_cfg()
        env = dict(os.environ)
        env["CSW_ROOT"] = self.cfg["rootfs"]
        env["POCKETNT_DPI"] = str(self.cfg["dpi"])
        env["POCKETNT_SCREEN_SIZE"] = self.cfg["res"]
        if not self.cfg["gpu_accel"]:
            env["POCKETNT_GPU"] = "0"
        return env

    def _ensure_installed(self) -> bool:
        rf = pathlib.Path(self.edt_root.text().strip() or self.cfg["rootfs"])
        if (rf / "Windows" / "System32" / "ntdll.dll").exists():
            return True
        QMessageBox.warning(self, "未安装 Windows 11 镜像", "请先在「镜像与日志」页面导入本地 ISO/ESD/WIM，或在线下载微软官方镜像。")
        self._switch_page(3)
        return False

    def _launch_desktop(self):
        if not self._ensure_installed():
            return
        self._append_log(f"[启动] Windows 11 桌面 ({self.cfg['res']}, {self.cfg['dpi']} DPI, GPU={self.cfg['gpu_accel']})")
        subprocess.Popen([str(CSW_LIB / "csw"), "desktop"], env=self._make_env())

    def _launch_builtin(self, title: str, args: list[str]):
        if not self._ensure_installed():
            return
        self._append_log(f"[快捷启动] {title}: {' '.join(args)}")
        subprocess.Popen([str(CSW_LIB / "csw"), "app", *args], env=self._make_env())

    def _launch_exe(self):
        if not self._ensure_installed():
            return
        f, _ = QFileDialog.getOpenFileName(
            self, "选择 Windows 可执行文件", str(pathlib.Path.home()),
            "Windows 程序 (*.exe *.msi *.bat *.cmd)",
        )
        if f:
            self._append_log(f"[启动应用] {f}")
            subprocess.Popen([str(CSW_LIB / "csw"), "app", f], env=self._make_env())

    def _import_local(self):
        f, _ = QFileDialog.getOpenFileName(
            self, "选择 Windows 11 ARM64 镜像", str(pathlib.Path.home()),
            "Windows 镜像 (*.esd *.wim *.iso)",
        )
        if f:
            self._start_setup(f, "")

    def _download_ms(self):
        lang = str(self.seg_lang.value())
        label, url, sha256, fname = MS_IMAGES[lang]
        reply = QMessageBox.question(
            self,
            "下载微软官方 Windows 11 ARM64",
            f"将从微软官方服务器下载：\n{label}\n\n"
            "安装期间需确保目标分区有约 11–13 GB 可用空间。是否立即开始？",
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
        )
        if reply != QMessageBox.StandardButton.Yes:
            return
        rf = pathlib.Path(self.edt_root.text().strip() or self.cfg["rootfs"])
        self._start_setup(str(rf.parent / fname), url, sha256)

    def _start_setup(self, img_path: str, url: str, sha256: str = ""):
        if self.setup_worker and self.setup_worker.isRunning():
            return
        self._switch_page(3)
        self.progress_card.setVisible(True)
        self.bar_setup.setValue(0)
        self.lbl_prog.setText("正在初始化安装任务…")
        self.btn_dl.setEnabled(False)
        self.btn_import.setEnabled(False)

        rf = pathlib.Path(self.edt_root.text().strip() or self.cfg["rootfs"])
        self.setup_worker = SetupWorker(img_path, rf, url, sha256)
        self.setup_worker.log_line.connect(self._append_log)
        self.setup_worker.progress.connect(self._on_setup_progress)
        self.setup_worker.finished_ok.connect(self._on_setup_done)
        self.setup_worker.start()

    def _on_setup_progress(self, pct: int, text: str):
        self.bar_setup.setValue(pct)
        self.lbl_prog.setText(text)

    def _on_setup_done(self, ok: bool, msg: str):
        self.btn_dl.setEnabled(True)
        self.btn_import.setEnabled(True)
        self._append_log(("[完成] " if ok else "[失败] ") + msg)
        self._refresh_live_metrics()
        if ok:
            QMessageBox.information(self, "安装完成", msg)
        else:
            self.progress_card.setVisible(False)
            QMessageBox.critical(self, "安装失败", msg)


def main():
    app = QApplication(sys.argv)
    app.setApplicationName("chromaos-subsystem-windows")
    app.setApplicationDisplayName("适用于 ChromaOS 的 Windows 子系统")
    app.setStyleSheet(STYLE_QSS)
    w = CswManagerWindow()
    w.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
