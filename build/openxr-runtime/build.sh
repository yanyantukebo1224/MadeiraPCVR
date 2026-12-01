#!/usr/bin/env bash
set -euo pipefail
ROOT="${ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}"
TC="$ROOT/toolchains/llvm-mingw-20260421-ucrt-macos-universal/bin"
BUILD="$ROOT/build/openxr-runtime-arm64ec"
DEST="$ROOT/app/Madeira/arm64ec-windows"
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
  -DCMAKE_CXX_FLAGS="-O2" \
  -DCMAKE_SHARED_LINKER_FLAGS="-static -Wl,--no-insert-timestamp"
cmake --build "$BUILD" --parallel "${JOBS:-8}"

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
