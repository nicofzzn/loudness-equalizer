#!/bin/sh
# Cross-compiles on Linux or in MSYS2 with mingw-w64: apt install g++-mingw-w64-x86-64
set -e
cd "$(dirname "$0")"; mkdir -p build
X=${CROSS-x86_64-w64-mingw32-}
F="-std=c++17 -O2 -Wall -DUNICODE -D_UNICODE -static -s"
${X}g++ $F -fno-exceptions -fno-rtti -shared -o build/LoudnessApo.dll src/apo.cpp src/apo.def -lole32 -luuid -ladvapi32
${X}windres -I src src/app.rc -o build/app.o
${X}g++ $F -municode -mwindows -o build/LoudnessEqualizer.exe src/main.cpp src/install.cpp build/app.o -lgdiplus -lgdi32 -lole32 -luuid -lshlwapi -lshell32 -ladvapi32
