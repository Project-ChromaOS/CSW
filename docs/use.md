# 使用指南（ChromaOS Subsystem for Windows）

## 启动方式

```bash
csw gui                           # 打开图形管理中心
csw desktop                       # 启动完整 Windows 11 桌面
csw app C:\Windows\System32\Taskmgr.exe   # 在图形会话中启动指定程序
csw run cmd.exe                   # 在当前终端直接运行 Windows 命令行程序
```

## 桌面交互与快捷键

- **无缝独立窗口**：在 Windows 桌面窗口内按 **`Ctrl + Alt + P`**（或 `Ctrl + 中键`），可将当前 Windows 窗口弹出为独立的原生 KDE Plasma 6 Wayland 窗口。
- **文件共享**：宿主机主目录 `$HOME` 自动映射为 Windows 内的 **`D:\`** 盘（卷标 `ChromaOS`）。
- **剪贴板与输入法**：与宿主机 KDE Wayland 共享剪贴板，并支持触控点击文本输入框时唤起系统虚拟键盘（IME）。
- **显示缩放与分辨率**：默认 `POCKETNT_DPI=192`、`POCKETNT_SCREEN_SIZE=1600x1068`，可通过环境变量自定义：
  ```bash
  POCKETNT_DPI=144 POCKETNT_SCREEN_SIZE=1920x1200 csw desktop
  ```

## 显卡与音频说明

- **D3D10 / D3D11 / Direct2D / DXGI / DXCore**：自动走 ChromaVK Vulkan 硬件加速（`csw-gpu` + `pntd3d.dll`），可通过 `POCKETNT_GPU=0` 临时切换为 WARP 软渲染排查图形问题。
- **任务管理器与设备管理器**：
  - `Taskmgr.exe` 性能页可实时查看 `GPU 0`（如 `Qualcomm(R) Adreno(TM) 830 GPU`）、引擎曲线、专用/共享显存及实时 GPU 温度。
  - `devmgmt.msc` 可枚举硬件设备并支持简体中文分类。
- **音频**：通过 `csw-sound` 自动连接宿主机 PipeWire / PulseAudio。

## 日志与问题排查

运行日志保存在 `~/.local/share/chromaos-windows/csw.log`。如需详细系统调用日志，可附加 `POCKETNT_LOG_LEVEL=debug` 运行后附带日志向 [Project-ChromaOS/CSW Issues](https://github.com/Project-ChromaOS/CSW/issues) 反馈。
