#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"

mkdir -p build/mingw-tests
cmake -S . -B build/mingw-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build/mingw-tests
ctest --test-dir build/mingw-tests --output-on-failure

mkdir -p dist/mingw-x64
VERSION=$(sed -nE 's/^project\(magpie-taskbar VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' CMakeLists.txt | tr -d '\r')
x86_64-w64-mingw32-g++-posix -std=c++17 -O2 -w -shared -static -static-libgcc -static-libstdc++ \
  -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0601 \
  -DMAGPIE_TASKBAR_VERSION="\"${VERSION}\"" \
  -Isrc -Ithird_party src/magpie_plugin.cpp src/http.cpp src/options_dialog.cpp src/magpie_taskbar.def \
  -o dist/mingw-x64/magpie-taskbar.dll -lwinhttp -lshell32 -lcomctl32 -luser32
