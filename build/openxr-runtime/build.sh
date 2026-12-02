#!/usr/bin/env bash
set -euo pipefail
ROOT="${ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}"
TC="$ROOT/toolchains/llvm-mingw-20260421-ucrt-macos-universal/bin"
BUILD="$ROOT/build/openxr-runtime-arm64ec"
DEST="$ROOT/app/Madeira/arm64ec-windows"

if ! command -v ninja >/dev/null 2>&1; then
  brew install ninja
fi
if [[ ! -x "$TC/arm64ec-w64-mingw32-clang++" ]]; then
  bash "$ROOT/tools/build/setup-llvm-mingw.sh"
fi
export PATH="$TC:$PATH"

[[ -x "$TC/arm64ec-w64-mingw32-clang" ]] || {
  echo "ERROR: ARM64EC llvm-mingw compiler is missing" >&2
  exit 1
}
[[ -x "$TC/arm64ec-w64-mingw32-clang++" ]] || {
  echo "ERROR: ARM64EC llvm-mingw C++ compiler is missing" >&2
  exit 1
}

cmake -S "$ROOT/openxr-runtime" -B "$BUILD" -G Ninja \
  -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_C_COMPILER="$TC/arm64ec-w64-mingw32-clang" \
  -DCMAKE_CXX_COMPILER="$TC/arm64ec-w64-mingw32-clang++" \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF \
  -DCMAKE_CXX_FLAGS="-O2 -DWINAPI_PARTITION_SYSTEM=0" \
  -DCMAKE_SHARED_LINKER_FLAGS="-static -Wl,--no-insert-timestamp"
# The SDK is added with EXCLUDE_FROM_ALL so ordinary runtime builds stay lean.
# Explicitly request the loader target; otherwise CMake builds only our runtime
# DLL and the packaging check fails because openxr_loader.dll was never linked.
cmake --build "$BUILD" --target MadeiraOpenXRRuntime openxr_loader --parallel "${JOBS:-8}"

[[ -s "$BUILD/MadeiraOpenXRRuntime.dll" ]] || {
  echo "ERROR: OpenXR runtime DLL was not produced" >&2
  exit 1
}
[[ -s "$BUILD/openxr_loader.dll" ]] || {
  echo "ERROR: OpenXR loader DLL was not produced" >&2
  exit 1
}
mkdir -p "$DEST"
cp "$BUILD/MadeiraOpenXRRuntime.dll" "$DEST/MadeiraOpenXRRuntime.dll"
cp "$BUILD/openxr_loader.dll" "$DEST/openxr_loader.dll"
cp "$ROOT/openxr-runtime/runtime_manifest.json" "$DEST/MadeiraOpenXRRuntime.json"

X64CXX="$TC/x86_64-w64-mingw32-clang++"
SDK_INCLUDE="$BUILD/_deps/openxr_sdk-src/include"
[[ -x "$X64CXX" ]] || {
  echo "ERROR: x86_64 llvm-mingw C++ compiler is missing" >&2
  exit 1
}
[[ -f "$SDK_INCLUDE/openxr/openxr_platform.h" ]] || {
  echo "ERROR: pinned OpenXR SDK headers are missing at $SDK_INCLUDE" >&2
  exit 1
}
"$X64CXX" -std=c++17 -O2 -static \
  -I "$SDK_INCLUDE" \
  "$ROOT/tests/openxr-smoke-game/main.cpp" \
  -o "$DEST/MadeiraOpenXRProbe.exe" \
  -ld3d11 -ldxgi -Wl,--no-insert-timestamp
[[ -s "$DEST/MadeiraOpenXRProbe.exe" ]] || {
  echo "ERROR: OpenXR D3D11 probe executable was not produced" >&2
  exit 1
}
