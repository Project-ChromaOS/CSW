# Contributing to ChromaOS Subsystem for Windows (CSW)

Thank you for helping improve CSW!

- **Test on your ChromaOS / ARM64 Linux device** and [file a report](https://github.com/Project-ChromaOS/CSW/issues/new/choose) with hardware details (SoC, GPU / Mesa Turnip / ChromaVK version, kernel version).
- **Report Windows programs** that fail to launch or misbehave, attaching `~/.local/share/chromaos-windows/csw.log`.
- **Contribute fixes or features** (DX9/DX12/Vulkan ICD hardware bridges, Wayland UX, syscall coverage). Open an issue first for large architectural changes.

## Clean-Room Policy

CSW contains **no Microsoft source code or binaries**, and must remain that way. Contributions may only rely on:

- Public Microsoft documentation, public SDK/WDK headers, and public symbol layouts;
- Runtime observations from outside (system call arguments, IOCTL layouts, and return values).

Never commit Windows binaries, DLLs, ESD/WIM/ISO images, or leaked/decompiled proprietary code.

## Scope

- **64-bit only**: Windows ARM64 natively and Windows x64 via Prism. 32-bit (x86) is out of scope.
- **License**: All contributions are licensed under [GNU General Public License v3.0 (GPL-3.0)](LICENSE), preserving upstream [everettjf/PocketNT](https://github.com/everettjf/PocketNT) attribution.

## Building

```bash
# Cross-compile csw-kernel, csw-setup, guest DLLs and shell
./chromaos/build.sh

# Build native ARM64 Linux host daemons & Qt6 Wayland frontend
cmake -S chromaos -B build/host
cmake --build build/host -j$(nproc)
```
