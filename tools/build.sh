#!/usr/bin/env bash
# Cross-compile the plugin DLL for Windows x64 with Zig (pip install ziglang), then lay out dist/medialoop/.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=dist/medialoop
rm -rf dist && mkdir -p "$OUT"
python3 -m ziglang c++ -target x86_64-windows-gnu -std=c++20 -O2 -shared \
  -Iinclude -Wall -Wno-missing-field-initializers -Wno-unused-function \
  -o "$OUT/plugin-medialoop64.dll" src/MediaLoop.cpp -luser32 -lkernel32
rm -f "$OUT"/*.pdb "$OUT"/*.lib
cp plugin.cfg "$OUT/"
cp README.md LICENSE "$OUT/"
echo "built $OUT/plugin-medialoop64.dll"
