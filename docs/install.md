# 安装与部署指南（ChromaOS / ARM64 Linux）

## 系统要求

- **架构与内核**：ARM64（AArch64）Linux，支持 48 位虚拟地址空间与 `seccomp`（推荐 ChromaOS / Fedora 45 ARM64，Linux 6.12+ / 7.4）。
- **图形驱动**：支持 Vulkan 1.1+（推荐 ChromaVK / Mesa Turnip Vulkan 1.4）以启用 D3D10/D3D11 硬件加速；无 Vulkan 时自动回退到 WARP 软件渲染。
- **磁盘空间**：约 13–15 GB 可用空间用于存放 Windows 11 ARM64 系统根文件系统（默认 `~/.local/share/chromaos-windows/rootfs`）。
- **Windows 镜像**：需自备合法的 Windows 11 ARM64 官方 `.esd` / `.wim` / `.iso` 镜像（本仓库不包含任何微软二进制文件）。

---

## 从源码构建

### 1. 交叉编译核心二进制与 Windows 客体驱动

需要 `zig`（推荐 0.14+）、`cmake` 与 `ninja`：

```bash
./chromaos/build.sh
```

完成后将生成：
- `build/chromaos/bin/csw-kernel`（静态 PIE 用户态 NT 内核）
- `build/chromaos/bin/csw-setup`（Windows ESD/WIM/ISO 安装工具）
- `build/chromaos/guest/{pntd3d.dll,pntd3d64.dll,pntaudio.dll,pntaudio64.dll,pntshell.exe}`

### 2. 在 ARM64 宿主机编译图形、音频与 Qt6 显示前端

在 ChromaOS / Fedora 45 ARM64 宿主机安装依赖并编译：

```bash
sudo dnf install -y gcc-c++ cmake vulkan-devel qt6-qtbase-devel
cmake -S chromaos -B build/host
cmake --build build/host -j$(nproc)
```

完成后将生成 `build/host/csw-gpu`、`build/host/csw-sound` 与 `build/host/csw-display`。

### 3. 安装到系统目录

```bash
sudo install -d /usr/libexec/chromaos-windows/guest
sudo install -m 0755 build/chromaos/bin/csw-kernel build/chromaos/bin/csw-setup /usr/libexec/chromaos-windows/
sudo install -m 0755 build/host/csw-gpu build/host/csw-sound build/host/csw-display /usr/libexec/chromaos-windows/
sudo install -m 0644 build/chromaos/guest/* /usr/libexec/chromaos-windows/guest/
sudo install -m 0755 chromaos/csw_manager.py /usr/libexec/chromaos-windows/csw_manager.py
sudo install -m 0755 chromaos/csw /usr/bin/csw
sudo install -m 0644 chromaos/chromaos-subsystem-windows.desktop /usr/share/applications/
```

---

## 初始化 Windows 11 ARM64 子系统

方式一（图形界面）：在应用启动器打开 **「适用于 ChromaOS 的 Windows 子系统」** 或终端运行 `csw gui`，选择下载或导入本地 Windows 11 ARM64 镜像完成安装。

方式二（命令行）：

```bash
# 检测 Vulkan 硬件加速支持
csw probe

# 从本地官方 ESD/WIM/ISO 安装
csw install /path/to/Windows11_ARM64.esd
```
