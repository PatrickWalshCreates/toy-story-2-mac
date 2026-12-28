#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# compile.sh <out.exe> <windows|console> <source.cpp> [file.res]: a C++ program for 64-bit Windows, on a Mac, with Homebrew's
# llvm and lld and the headers and libraries of the kit (KIT, tools/win_kit.py)
set -euo pipefail
K="${KIT:-work/win/kit}"; L="${LLVM:-/opt/homebrew/opt/llvm}"; out=$1 kind=$2 src=$3; shift 3
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir "$T/site"
sed -e 's|_HAS_THREAD_API_WIN32 0|_HAS_THREAD_API_WIN32 1|; s|_HAS_VENDOR_AVAILABILITY_ANNOTATIONS 1|_HAS_VENDOR_AVAILABILITY_ANNOTATIONS 0|; s|_PSTL_BACKEND_LIBDISPATCH|_PSTL_BACKEND_STD_THREAD|' \
  "$L/include/c++/v1/__config_site" >"$T/site/__config_site"
"$L/bin/clang++" --target=x86_64-w64-windows-gnu -nostdinc -nostdinc++ -isystem "$T/site" -isystem "$L/include/c++/v1" \
  -isystem "$("$L/bin/clang" -print-resource-dir)/include" -isystem "$K/cc/include/4" -D__MSVCRT_VERSION__=0xE00 -D_WIN32_WINNT=0x0a00 \
  -D_LIBCPP_DISABLE_EXTERN_TEMPLATE -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -c "$src" -o "$T/a.obj"
libs=(); while read -r n; do libs+=("$K/cc/lib/$n"); done <"$K/cc/lib/order.txt"
"${LLD:-lld-link}" -lldmingw -NOLOGO -BUILD-ID:NO -MACHINE:X64 -OPT:REF "-SUBSYSTEM:$kind" -ALTERNATENAME:__image_base__=__ImageBase \
  "-OUT:$out" "$T/a.obj" "$@" "${libs[@]}"
