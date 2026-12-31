#!/bin/bash
# registry-test.sh <folder of llvm-mingw's bin> <output.exe>
cd "$(dirname "$0")/.." && "$1/i686-w64-mingw32-clang++.exe" -O1 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0601 tests/registry-test.cpp src/mod/registry.cpp \
  src/common/cdkey.cpp src/common/util.cpp -x c third_party/minhook/src/buffer.c third_party/minhook/src/hook.c third_party/minhook/src/trampoline.c third_party/minhook/src/hde/hde32.c \
  -o "$2" -Wl,--allow-multiple-definition -static -s -lcrypt32 -lshell32 -lole32 -luuid -ladvapi32
