#!/usr/bin/env python3
"""适用于 ChromaOS 的 Windows 子系统 (ChromaOS Subsystem for Windows / CSW) 图形管理中心."""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys

os.environ.setdefault("QT_QPA_PLATFORM", "wayland")

from PyQt6.QtCore import Qt, QThread, pyqtSignal
from PyQt6.QtGui import QFont
from PyQt6.QtWidgets import (
    QApplication,
    QCheckBox,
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
        "简体中文 (Windows 11 26H2 ARM64, 6.66 GB)",
        "http://dl.delivery.mp.microsoft.com/filestreamingservice/files/46ffa33a-ee7f-4ca7-83c8-1505e8816c76/"
        "26300.10251.261209-2346.26h2_ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_zh-cn.esd",
        "b67c917daca0104ec1c01e35048f569026539d7f4ed082997d9200b7b055a795",
    ),
    "en-US": (
        "English (Windows 11 26H2 ARM64, 6.44 GB)",
        "http://dl.delivery.mp.microsoft.com/filestreamingservice/files/a59019b7-e04b-4a43-8182-4b30dbd9e1f2/"
        "26300.10251.261209-2346.26h2_ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_en-us.esd",
        "72a1aa95966f4b077f97a048dcdbdc09166a9bb0b8a43effd384f3976783c77a",
    ),
}

STYLE_QSS = """
QMainWindow, QWidget { background: #0e1118; color: #e8eef7; font-family: "Noto Sans CJK SC", "Noto Sans", sans-serif; }
QFrame#card { background: #161b26; border: 1px solid #263044; border-radius: 12px; }
QLabel#title { font-size: 20px; font-weight: 700; color: #ffffff; }
QLabel#sub { font-size: 12px; color: #90a2bd; }
QLabel#badge_ok { background: #133928; color: #5ce6a0; border: 1px solid #1f6b47; border-radius: 6px; padding: 3px 8px; font-weight: 600; }
QLabel#badge_warn { background: #3b2a12; color: #ffbe55; border: 1px solid #78531b; border-radius: 6px; padding: 3px 8px; font-weight: 600; }
QPushButton { background: #222b3d; color: #e8eef7; border: 1px solid #354461; border-radius: 8px; padding: 8px 14px; font-weight: 600; }
QPushButton:hover { background: #2c3850; }
QPushButton#primary { background: #2563eb; border-color: #3b82f6; color: #ffffff; }
QPushButton#primary:hover { background: #1d4ed8; }
QLineEdit, QComboBox, QTextEdit { background: #10141e; color: #e8eef7; border: 1px solid #2b374e; border-radius: 7px; padding: 6px 8px; }
QProgressBar { background: #10141e; border: 1px solid #2b374e; border-radius: 6px; text-align: center; height: 20px; }
QProgressBar::chunk { background: #2563eb; border-radius: 5px; }
"""


class SetupWorker(QThread):
    log_line = pyqtSignal(str)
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
                self.log_line.emit(f"[下载] 正在从微软官方服务器下载 Windows 11 26H2 ARM64 ESD...\n{self.download_url}")
                proc = subprocess.Popen(
                    ["curl", "-fL", "--retry", "5", "-C", "-", "-A", "ChromaOS", "-o", str(img), self.download_url],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
                )
                for line in proc.stdout:
                    self.log_line.emit(line.rstrip())
                if proc.wait() != 0:
                    self.finished_ok.emit(False, "下载微软 Windows 11 ARM64 镜像失败，请检查网络连接。")
                    return
                if self.expected_sha256:
                    self.log_line.emit("[校验] 正在校验 SHA-256 完整性...")
                    h = hashlib.sha256()
                    with img.open("rb") as fh:
                        for chunk in iter(lambda: fh.read(4 * 1024 * 1024), b""):
                            h.update(chunk)
                    got = h.hexdigest().lower()
                    if got != self.expected_sha256.lower():
                        self.finished_ok.emit(False, f"SHA-256 校验失败: {got}")
                        return
                    self.log_line.emit(f"[校验] SHA-256 通过: {got[:16]}...")

            setup_bin = str(CSW_LIB / "csw-setup")
            self.log_line.emit(f"[解析] 扫描镜像版本列表: {img}")
            lst = subprocess.check_output([setup_bin, "list", str(img)], text=True)
            idx = "1"
            for row in lst.splitlines():
                cols = row.split("\t")
                if len(cols) >= 7 and cols[1] == "Professional" and cols[4] == "12" and cols[6] == "Client":
                    idx = cols[0]
                    break
            self.log_line.emit(f"[安装] 正在多线程解压 Windows 11 Pro ARM64 (index={idx}) -> {self.root_dir} ...")
            p = subprocess.Popen([setup_bin, "install", str(img), idx, str(self.root_dir)],
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            for line in p.stdout:
                self.log_line.emit(line.rstrip())
            if p.wait() != 0:
                self.finished_ok.emit(False, "csw-setup 解压安装失败，请查看日志。")
                return

            guest_dir = CSW_LIB / "guest"
            sys32 = self.root_dir / "Windows" / "System32"
            if guest_dir.is_dir() and sys32.is_dir():
                for name in ("pntd3d.dll", "pntd3d64.dll", "pntaudio.dll", "pntaudio64.dll", "pntshell.exe"):
                    src = guest_dir / name
                    if src.exists():
                        shutil.copy2(src, sys32 / name)
                        self.log_line.emit(f"[注入] 已部署 ChromaOS 驱动组件: {name}")
            self.finished_ok.emit(True, "Windows 11 ARM64 子系统安装完成！")
        except Exception as e:
            self.finished_ok.emit(False, f"安装异常: {e}")


class CswManagerWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("适用于 ChromaOS 的 Windows 子系统")
        self.resize(860, 680)
        self.cfg = self._load_cfg()
        self.worker = None
        self._build_ui()
        self._refresh_status()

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
        self.cfg["dpi"] = int(self.cmb_dpi.currentData())
        self.cfg["gpu_accel"] = self.chk_gpu.isChecked()
        self.cfg["res"] = self.cmb_res.currentText()
        CFG_PATH.write_text(json.dumps(self.cfg, indent=2, ensure_ascii=False))

    def _build_ui(self):
        root = QWidget()
        lay = QVBoxLayout(root)
        lay.setContentsMargins(18, 16, 18, 16)
        lay.setSpacing(12)

        hdr = QLabel("适用于 ChromaOS 的 Windows 子系统 (CSW)")
        hdr.setObjectName("title")
        sub = QLabel("原生 ARM64 用户态 NT 内核 · 零虚拟机直跑 Win11 ARM64 + 原生 Prism x64 · ChromaVK Vulkan 1.4 硬件加速 · PipeWire 音频")
        sub.setObjectName("sub")
        lay.addWidget(hdr)
        lay.addWidget(sub)

        # Status card
        c_st = QFrame(); c_st.setObjectName("card")
        g_st = QHBoxLayout(c_st)
        self.lbl_page = QLabel("页大小: 检测中")
        self.lbl_gpu = QLabel("ChromaVK GPU: 检测中")
        self.lbl_img = QLabel("Windows 镜像: 检测中")
        self.lbl_disk = QLabel("可用空间: 检测中")
        for w in (self.lbl_page, self.lbl_gpu, self.lbl_img, self.lbl_disk):
            g_st.addWidget(w)
        g_st.addStretch()
        btn_probe = QPushButton("重新检测")
        btn_probe.clicked.connect(self._refresh_status)
        g_st.addWidget(btn_probe)
        lay.addWidget(c_st)

        # Launch card
        c_run = QFrame(); c_run.setObjectName("card")
        g_run = QGridLayout(c_run)
        g_run.setSpacing(10)

        self.edt_root = QLineEdit(self.cfg["rootfs"])
        btn_browse_root = QPushButton("选择目录")
        btn_browse_root.clicked.connect(self._pick_root)

        self.cmb_res = QComboBox()
        self.cmb_res.addItems(["1600x1068", "1920x1280", "2400x1600", "1280x800"])
        self.cmb_res.setCurrentText(self.cfg["res"])

        self.cmb_dpi = QComboBox()
        for v, lbl in ((96, "100% (96 DPI)"), (144, "150% (144 DPI)"), (192, "200% (192 DPI · 推荐)"), (240, "250% (240 DPI)")):
            self.cmb_dpi.addItem(lbl, v)
        idx = self.cmb_dpi.findData(self.cfg["dpi"])
        if idx >= 0:
            self.cmb_dpi.setCurrentIndex(idx)

        self.chk_gpu = QCheckBox("启用 ChromaVK Adreno 830 D3D11→Vulkan 硬件加速")
        self.chk_gpu.setChecked(bool(self.cfg["gpu_accel"]))

        g_run.addWidget(QLabel("子系统根目录 (C:):"), 0, 0)
        g_run.addWidget(self.edt_root, 0, 1, 1, 2)
        g_run.addWidget(btn_browse_root, 0, 3)
        g_run.addWidget(QLabel("初始分辨率:"), 1, 0)
        g_run.addWidget(self.cmb_res, 1, 1)
        g_run.addWidget(QLabel("界面缩放:"), 1, 2)
        g_run.addWidget(self.cmb_dpi, 1, 3)
        g_run.addWidget(self.chk_gpu, 2, 0, 1, 4)

        row_btns = QHBoxLayout()
        self.btn_desktop = QPushButton("启动 Windows 11 桌面")
        self.btn_desktop.setObjectName("primary")
        self.btn_desktop.clicked.connect(self._launch_desktop)

        self.btn_exe = QPushButton("运行指定 .exe 程序")
        self.btn_exe.clicked.connect(self._launch_exe)

        self.btn_import = QPushButton("导入本地 ISO/ESD/WIM")
        self.btn_import.clicked.connect(self._import_local)

        self.btn_dl = QPushButton("在线下载微软官方 Win11 ARM64")
        self.btn_dl.clicked.connect(self._download_ms)

        for b in (self.btn_desktop, self.btn_exe, self.btn_import, self.btn_dl):
            row_btns.addWidget(b)
        g_run.addLayout(row_btns, 3, 0, 1, 4)
        lay.addWidget(c_run)

        tip = QLabel("提示：在 Windows 桌面窗口内按 Ctrl+Alt+P（或 Ctrl+中键）可将任意 Windows 应用弹出为独立的原生 KDE Wayland 无缝窗口；宿主机主目录自动映射为 D:\\。")
        tip.setObjectName("sub")
        tip.setWordWrap(True)
        lay.addWidget(tip)

        self.txt_log = QTextEdit()
        self.txt_log.setReadOnly(True)
        self.txt_log.setFont(QFont("Noto Sans Mono", 9))
        lay.addWidget(self.txt_log, 1)

        self.setCentralWidget(root)

    def _append_log(self, msg: str):
        self.txt_log.append(msg)

    def _refresh_status(self):
        ps = os.sysconf("SC_PAGE_SIZE")
        self.lbl_page.setText(f"页大小: {ps // 1024} KB")
        self.lbl_page.setObjectName("badge_ok" if ps == 4096 else "badge_warn")

        # GPU probe
        gpu_bin = CSW_LIB / "csw-gpu"
        gpu_ok = False
        gpu_txt = "ChromaVK GPU: 未构建"
        if gpu_bin.exists():
            try:
                r = subprocess.run([str(gpu_bin), "--probe"], capture_output=True, text=True, timeout=15)
                lines = [x.strip() for x in (r.stdout + "\n" + r.stderr).splitlines() if x.strip()]
                if r.returncode == 0 and any(x == "ok" for x in lines):
                    gpu_ok = True
                    gpu_txt = "ChromaVK GPU: 就绪"
                else:
                    gpu_txt = f"ChromaVK GPU: 软渲染回退"
                self._append_log("[GPU 探测] " + " | ".join(lines[-4:]))
            except Exception as e:
                gpu_txt = f"ChromaVK GPU: 异常"
                self._append_log(f"[GPU 探测异常] {e}")
        self.lbl_gpu.setText(gpu_txt)
        self.lbl_gpu.setObjectName("badge_ok" if gpu_ok else "badge_warn")

        rf = pathlib.Path(self.edt_root.text().strip() or self.cfg["rootfs"])
        has_win = (rf / "Windows" / "System32" / "ntdll.dll").exists()
        self.lbl_img.setText("Windows 11: 已就绪" if has_win else "Windows 11: 未安装")
        self.lbl_img.setObjectName("badge_ok" if has_win else "badge_warn")

        target_disk = rf if rf.exists() else pathlib.Path.home()
        free_gb = shutil.disk_usage(target_disk).free / (1024 ** 3)
        self.lbl_disk.setText(f"可用空间: {free_gb:.1f} GB")
        self.lbl_disk.setObjectName("badge_ok" if free_gb >= 6.0 else "badge_warn")

        for w in (self.lbl_page, self.lbl_gpu, self.lbl_img, self.lbl_disk):
            w.style().unpolish(w)
            w.style().polish(w)

    def _pick_root(self):
        d = QFileDialog.getExistingDirectory(self, "选择 Windows 子系统目录", self.edt_root.text())
        if d:
            self.edt_root.setText(d)
            self._save_cfg()
            self._refresh_status()

    def _make_env(self):
        self._save_cfg()
        env = dict(os.environ)
        env["CSW_ROOT"] = self.cfg["rootfs"]
        env["POCKETNT_DPI"] = str(self.cfg["dpi"])
        env["POCKETNT_SCREEN_SIZE"] = self.cfg["res"]
        if not self.cfg["gpu_accel"]:
            env["POCKETNT_GPU"] = "0"
        return env

    def _launch_desktop(self):
        rf = pathlib.Path(self.edt_root.text().strip())
        if not (rf / "Windows" / "System32" / "ntdll.dll").exists():
            QMessageBox.warning(self, "未安装 Windows 镜像", "请先导入本地 Windows 11 ARM64 ISO/ESD/WIM，或点击在线下载微软官方镜像。")
            return
        self._append_log(f"[启动] 正在启动 Windows 11 桌面 ({self.cfg['res']}, {self.cfg['dpi']} DPI, GPU={self.cfg['gpu_accel']})...")
        subprocess.Popen([str(CSW_LIB / "csw"), "desktop"], env=self._make_env())

    def _launch_exe(self):
        rf = pathlib.Path(self.edt_root.text().strip())
        if not (rf / "Windows" / "System32" / "ntdll.dll").exists():
            QMessageBox.warning(self, "未安装 Windows 镜像", "请先安装 Windows 11 ARM64 镜像。")
            return
        f, _ = QFileDialog.getOpenFileName(self, "选择 Windows 可执行文件", str(pathlib.Path.home()), "Windows 程序 (*.exe *.msi *.bat *.cmd)")
        if f:
            self._append_log(f"[启动应用] {f}")
            subprocess.Popen([str(CSW_LIB / "csw"), "app", f], env=self._make_env())

    def _import_local(self):
        f, _ = QFileDialog.getOpenFileName(self, "选择 Windows 11 ARM64 镜像", str(pathlib.Path.home()), "Windows 镜像 (*.esd *.wim *.iso)")
        if not f:
            return
        self._start_setup(f, "")

    def _download_ms(self):
        reply = QMessageBox.question(
            self, "下载微软官方 Windows 11 ARM64",
            "将直接从微软官方服务器下载 Windows 11 26H2 ARM64 简体中文 ESD (~6.4 GB) 并解压安装。\n"
            "安装期间需确保目标分区有约 11 GB 可用空间（或先选择外接存储目录）。\n\n是否开始？",
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No
        )
        if reply != QMessageBox.StandardButton.Yes:
            return
        rf = pathlib.Path(self.edt_root.text().strip())
        dl_path = str(rf.parent / "win11_arm64_zh-cn.esd")
        self._start_setup(dl_path, MS_IMAGES["zh-CN"][1], MS_IMAGES["zh-CN"][2])

    def _start_setup(self, img_path: str, url: str, sha256: str = ""):
        if self.worker and self.worker.isRunning():
            return
        rf = pathlib.Path(self.edt_root.text().strip())
        self.worker = SetupWorker(img_path, rf, url, sha256)
        self.worker.log_line.connect(self._append_log)
        self.worker.finished_ok.connect(self._on_setup_done)
        self.worker.start()

    def _on_setup_done(self, ok: bool, msg: str):
        self._append_log(("[完成] " if ok else "[失败] ") + msg)
        self._refresh_status()
        if ok:
            QMessageBox.information(self, "安装完成", msg)
        else:
            QMessageBox.critical(self, "安装失败", msg)


def main():
    app = QApplication(sys.argv)
    app.setStyleSheet(STYLE_QSS)
    w = CswManagerWindow()
    w.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
