# 适用于 ChromaOS 的 Windows 子系统 (ChromaOS Subsystem for Windows / CSW)

**在 ChromaOS ARM64 Linux 桌面系统上免虚拟机原生运行未修改的 Windows 11 ARM64、x64 与 32 位 x86 程序，深度集成 ChromaVK (Vulkan 1.4) 硬件加速、PipeWire 音频、Qt6 Wayland 无缝窗口与实时硬件遥测。**

> **开源声明**：本项目基于 [everettjf/PocketNT](https://github.com/everettjf/PocketNT)（已同步至 **v0.2.5**，GPL-3.0）移植并面向 ChromaOS 原生 Linux ARM64 桌面环境（Fedora 45 / KDE Plasma 6 Wayland / Adreno 830）进行系统级扩展，遵循 **GNU General Public License v3.0 (GPL-3.0)** 协议发布。本仓库**不包含任何微软 Windows 二进制文件、DLL 或安装镜像**。

---

## 实机效果（Xiaomi Pad 8 Pro · Snapdragon 8 Elite · Adreno 830）

![ChromaOS Subsystem for Windows Control Center](docs/images/csw-manager-ui.png)

| Windows 11 任务管理器（`GPU 0` + 实时温度与显存） | Windows 11 设备管理器（`\Device\DeviceApi\CMApi` 简体中文） |
| --- | --- |
| ![Windows 11 Task Manager showing GPU 0 Qualcomm Adreno 830 GPU](docs/images/csw-taskmgr-gpu0.png) | ![Windows 11 Device Manager with localized Chinese categories](docs/images/csw-devmgmt-zh.png) |

---

## 核心特性

- **原生 Linux ARM64 用户态 NT 内核（`csw-kernel`，同步上游 v0.2.5）**
  - 采用静态 PIE（`aarch64-linux-musl`）构建并高地址映射（`~0xaaaa...`），完全避开 Windows 128 TB 用户态虚拟地址空间，无需虚拟机或 KVM。
  - 基于 `seccomp` 拦截 Windows `svc` 系统调用，直接加载官方 Windows 11 ARM64 系统 DLL；**支持 ARM64 原生、x64（Prism）及 32 位 x86（WOW64）程序与 32 位安装器**。
  - 完整支持 `.iso`/UDF 光盘镜像挂载（`E:`）、Unity/游戏 Waitable SwapChain 帧同步、鼠标 Raw Input 与 `ClipCursor`、Java（OpenJDK 25 / HMCL）、WebView2 以及任务管理器 CPU/GPU 全量遥测。
- **ChromaVK / Vulkan 1.4 硬件加速（`csw-gpu` + `pntd3d.dll`）**
  - 原生实现 **Direct3D 10 / 10.1 / 11 / 11.1**（Feature Level `10_0` / `10_1` / `11_0`、SM4/SM5、曲面细分、计算着色器、BPTC、MSAA）、**Direct2D / DirectWrite / DirectComposition / DXGI / DXCore** 硬件加速。
  - 完整实现 **WDDM 2.4 DXGK 遥测**（`NtDxgkIsFeatureEnabled`、`NtGdiDdDDIQueryStatistics`、`KMTQAITYPE_GETNODEMETADATA`、`KMTQAITYPE_NODEPERFDATA`、`KMTQAITYPE_ADAPTERPERFDATA`）与 5 组 **GPU PCW 性能计数器**，任务管理器原生显示 `GPU 0`（如 `Qualcomm(R) Adreno(TM) 830 GPU`）、4 引擎图表、专用/共享显存及 Adreno 实时温度。
- **内核态 PnP 设备树与中文设备管理器（`\Device\DeviceApi\CMApi`）**
  - 完整实现 Configuration Manager 设备枚举、`SetupDi` 接口属性与 `DEVPKEY_Gpu_*` 扩展，并支持简体中文（`LCID 0x804`）设备分类本地化。
- **ChromaOS / KDE Plasma 6 Wayland 桌面集成（`csw-display` + `csw_manager.py` + `csw`）**
  - 原生 Qt6 Wayland 显示前端，支持触控手势、双向剪贴板共享、虚拟键盘（IME）唤起与 `Ctrl+Alt+P` 无缝单窗口弹出；宿主机主目录自动映射为 `D:\`。
  - 原生 PipeWire / PulseAudio 音频守护进程（`csw-sound`）。
  - 提供统一命令行工具 `csw` 与图形管理中心，支持从本地或微软官方源下载解包 Windows 11 ARM64 ESD/WIM/ISO。

---

## 图形 API 支持矩阵

| 图形 API | 运行方式 | 说明 |
|---|---|---|
| **Direct3D 11 / 11.1** | ✅ 硬件加速（Vulkan） | `pntd3d*.dll`（ARM64 / x64 / x86）+ DXBC→SPIR-V + `csw-gpu`（FL `10_0` / `10_1` / `11_0`，SM4/SM5，含 Adreno 专项修复） |
| **Direct3D 10 / 10.1** | ✅ 硬件加速（Vulkan） | 复用 D3D11 Vulkan 渲染管线 |
| **Direct2D / DirectWrite / DWM / DirectComposition** | ✅ 硬件加速（Vulkan） | Windows 11 桌面、现代应用、Edge 与 WebView2 加速 |
| **DXGI / DXCore** | ✅ 完整支持 | 硬件适配器枚举、Waitable SwapChain、显存预算、任务管理器 `GPU 0` 实时遥测 |
| **Vulkan ICD（实验性）** | 🧪 框架就绪 | `csw-vk` 宿主守护进程 + `pntvk*.dll` 客户端 ICD（已通过 Adreno 830 三角形自检） |
| **Direct3D 12** | ⚠️ 软件渲染（WARP） | 通过 `d3d10warp.dll` 兼容回退 |
| **Direct3D 9** | ⚠️ 软件渲染（WARP） | 通过 `d3d10warp.dll` 兼容回退 |
| **OpenGL（`opengl32.dll`）** | ⚠️ 仅系统内置 1.1 软渲染 | 暂无硬件 ICD（应用可借助 ANGLE/D3D11 后端） |
| **GDI / GDI+ / User32** | ✅ 完整支持 | 传统 Win32 界面、控件与字体合成 |

---

## 目录结构

- [`kernel/`](kernel/) — 用户态 NT 内核（`csw-kernel`），含 Linux ARM64 适配、`\Device\DeviceApi\CMApi`、GPU PCW 计数器与 WDDM 2.4 DXGK 遥测
- [`driver/umd/`](driver/umd/) — Windows 客体 D3D11 用户态驱动（`pntd3d.dll` / `pntd3d64.dll`）
- [`driver/gpu/`](driver/gpu/) — 宿主 Vulkan 渲染服务（`csw-gpu`）与 DXBC→SPIR-V 转译器
- [`driver/audio/`](driver/audio/) & [`driver/sound/`](driver/sound/) — WASAPI/Wave 客体驱动与宿主 PipeWire/PulseAudio 服务（`csw-sound`）
- [`shell/`](shell/) — Windows 桌面外壳（`pntshell.exe`）
- [`setup/`](setup/) — Windows 11 ARM64 ESD / WIM / ISO 解包安装器（`csw-setup`）
- [`chromaos/`](chromaos/) — ChromaOS 桌面集成组件（`csw` CLI、`csw-display` Qt6 Wayland 前端、`csw_manager.py` 图形管理中心、桌面入口与构建脚本）
- [`docs/`](docs/) — 安装指南（[install.md](docs/install.md)）、使用说明（[use.md](docs/use.md)）、架构设计（[architecture.md](docs/architecture.md)）、已测试软件列表（[programs.md](docs/programs.md)）与路线图（[roadmap.md](docs/roadmap.md)）

---

## 快速构建与使用

### 1. 交叉编译内核与 Windows 客体组件（需要 Zig 与 CMake/Ninja）

```bash
./chromaos/build.sh
```

输出产物位于 `build/chromaos/bin/`（`csw-kernel`、`csw-setup`）与 `build/chromaos/guest/`（`pntd3d*.dll`、`pntaudio*.dll`、`pntshell.exe`）。

### 2. 在 ChromaOS ARM64 宿主机编译图形/音频/显示前端

```bash
cmake -S chromaos -B build/host
cmake --build build/host -j$(nproc)
```

需要宿主机安装 `vulkan-devel` 与 `qt6-qtbase-devel`（PipeWire/PulseAudio 音频通过 `dlopen` 动态加载，无需额外开发包）。

### 3. 日常命令

```bash
csw gui                           # 打开图形管理中心
csw probe                         # 检测 ChromaVK Vulkan 硬件加速状态
csw install <win11_arm64.esd>     # 从本地镜像安装 Windows 11 ARM64 子系统
csw desktop                       # 启动完整 Windows 11 桌面（Ctrl+Alt+P 弹出无缝独立窗口）
csw app C:\Windows\System32\Taskmgr.exe
csw run cmd.exe
```

更多细节请参阅 [docs/install.md](docs/install.md) 与 [docs/use.md](docs/use.md)。

---

## 已知限制与安全提示

- 支持 **ARM64 原生、x64（Prism）及 32 位 x86（WOW64）** 程序；首次升级老镜像可通过 `csw-setup add <win11.esd> <idx> <rootfs> x86` 无损补装 `SysWOW64`（约 1.1 GB）。
- 暂不支持微软商店 UWP/MSIX 打包应用（如新版开始菜单/设置）、打印、Windows 防火墙与任务计划程序。
- **安全边界**：Windows 程序以当前 Linux 用户权限运行；子系统内部不强制实施 Windows ACL、受限令牌或应用容器沙箱，请勿运行不可信程序。详见 [SECURITY.md](SECURITY.md)。

---

## 许可证与上游致谢

- **许可证**：[GNU General Public License v3.0 (GPL-3.0)](LICENSE)。
- **上游致谢**：衷心感谢 [everettjf/PocketNT](https://github.com/everettjf/PocketNT) 及其贡献者奠定的用户态 NT 内核、DXBC→SPIR-V 编译器与 ARM64/x64 Prism 运行时基础。本项目保留原著作权与 GPL-3.0 许可条款，并在此基础上开发了面向 ChromaOS / Linux ARM64 桌面的完整子系统实现。
