#!/usr/bin/env bash
# Build script for ChromaOS Subsystem for Windows (CSW)
# Cross-compiles guest DLLs/shell and static aarch64-linux-musl csw-kernel & csw-setup using Zig.
set -euo pipefail

SRC="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_ROOT="${BUILD_ROOT:-/tmp/csw-zig-build}"
OUT="${OUT:-$SRC/build/chromaos}"
ZIG="${ZIG:-$(command -v zig)}"

mkdir -p "$BUILD_ROOT" "$OUT/bin" "$OUT/guest"

echo "=== Zig: $("$ZIG" version) ==="
echo "=== 1. Building Windows Guest Drivers (ARM64 + x64 + x86 WOW64) ==="
cd "$SRC"
for spec in "aarch64:" "x86_64:64" "x86:32"; do
  cpu="${spec%%:*}"
  to="${spec##*:}"
  "$ZIG" c++ -target "${cpu}-windows-gnu" -O2 -s -fno-exceptions -fno-rtti -shared \
    -Wall -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type -Wno-pragma-pack \
    -o "$OUT/guest/pntd3d${to}.dll" driver/umd/*.cpp driver/umd/pntd3d.def -luser32 -lntdll
  rm -f "$OUT/guest/pntd3d${to}.lib" "$OUT/guest/pntd3d${to}.pdb"

  "$ZIG" c++ -target "${cpu}-windows-gnu" -std=c++20 -O2 -s -fno-exceptions -fno-rtti -fms-extensions -shared \
    -Wall -Wno-unused-parameter -Wno-missing-field-initializers \
    -o "$OUT/guest/pntaudio${to}.dll" driver/audio/*.cpp driver/audio/pntaudio.def -lole32 -luser32
  rm -f "$OUT/guest/pntaudio${to}.lib" "$OUT/guest/pntaudio${to}.pdb"

  "$ZIG" c++ -target "${cpu}-windows-gnu" -std=c++20 -O2 -s -fno-exceptions -fno-rtti -shared \
    -Wall -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type \
    -o "$OUT/guest/pntvk${to}.dll" driver/vulkan/icd_dll.cpp driver/vulkan/icd_client.cpp driver/vulkan/pntvk.def -lgdi32 -lkernel32
  rm -f "$OUT/guest/pntvk${to}.lib" "$OUT/guest/pntvk${to}.pdb"
done

echo "=== 2. Building Windows ARM64 Shell (pntshell.exe) ==="
"$ZIG" c++ -std=c++20 -target aarch64-windows-gnu -O2 -s -fno-exceptions -fno-rtti -municode -Wl,--subsystem,windows \
  -DUNICODE -D_UNICODE \
  -Wall -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type -Wno-pragma-pack \
  -o "$OUT/guest/pntshell.exe" shell/*.cpp \
  -luser32 -lgdi32 -lshell32 -lole32 -luuid -ladvapi32 -lwindowscodecs -lversion -lcomctl32 -lshlwapi -lsecur32 -lnetapi32
rm -f "$OUT/guest/pntshell.pdb"

echo "=== 3. Building static aarch64-linux-musl csw-kernel & csw-setup ==="
cat > "$BUILD_ROOT/zig-cxx-aarch64-musl.sh" <<WRAP
#!/bin/sh
exec "$ZIG" c++ -target aarch64-linux-musl "\$@"
WRAP
cat > "$BUILD_ROOT/zig-cc-aarch64-musl.sh" <<WRAP
#!/bin/sh
exec "$ZIG" cc -target aarch64-linux-musl "\$@"
WRAP
chmod +x "$BUILD_ROOT/zig-cxx-aarch64-musl.sh" "$BUILD_ROOT/zig-cc-aarch64-musl.sh"

cmake -S "$SRC/kernel" -B "$BUILD_ROOT/cmake" -G Ninja \
  -DCMAKE_SYSTEM_NAME=Linux \
  -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER="$BUILD_ROOT/zig-cc-aarch64-musl.sh" \
  -DCMAKE_CXX_COMPILER="$BUILD_ROOT/zig-cxx-aarch64-musl.sh" \
  -DCMAKE_ASM_COMPILER="$BUILD_ROOT/zig-cc-aarch64-musl.sh" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCSW_BUILD_KERNEL=ON \
  -DCSW_BUILD_SETUP=ON \
  -DCSW_BUILD_HOST_DRIVERS=OFF

cmake --build "$BUILD_ROOT/cmake" -j"$(nproc)"
cp -f "$BUILD_ROOT/cmake/csw-kernel" "$OUT/bin/csw-kernel"
cp -f "$BUILD_ROOT/cmake/csw-setup" "$OUT/bin/csw-setup"

echo "=== Built CSW cross-compiled artifacts in $OUT ==="
ls -lh "$OUT/bin/" "$OUT/guest/"
echo "Next: on your ARM64 ChromaOS host, build host daemons & Qt6 display frontend:"
echo "  cmake -S chromaos -B build/host && cmake --build build/host -j\$(nproc)"
