#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Development build for Windows, on a Mac: tools/build_win.sh  -> work/win/dev/toy2.exe
# From the C that tools/build.sh made, with the kit of tools/win_kit.py and LLVM's clang and lld-link (Homebrew: llvm, lld).
set -euo pipefail
cd "$(dirname "$0")/../.."
export K=work/win/kit O=work/win/obj G=work/toy2/gen S=Shared/games/toy2 CC="${CC:-/opt/homebrew/opt/llvm/bin/clang}"; D=work/win/dev
mkdir -p $O $D
{ ls $G/*.c $K/runtime/win32/main.c $S/*.c Shared/runtime/*.c; } | xargs -P 6 -I{} bash -c '
  s=$1; o=$O/$(basename "${s%.c}").obj; opt=-O2; [[ $s == $G/* ]] && opt=-O1
  if [ ! -f "$o" ] || [ "$s" -nt "$o" ] || { [[ $s != $G/* ]] && [ -n "$(find Shared $G -name "*.h" -newer "$o" -o -name glide.c -newer "$o")" ]; }; then
    $CC --target=x86_64-w64-windows-gnu -nostdinc -isystem "$($CC -print-resource-dir)/include" -isystem $K/cc/include/4 \
      -D__MSVCRT_VERSION__=0xE00 -D_WIN32_WINNT=0x0a00 -D__CRT__NO_INLINE -D__USE_MINGW_ANSI_STDIO=1 -D_FILE_OFFSET_BITS=64 -D_CRT_RAND_S \
      -include $K/runtime/compat/win_compat.h -march=x86-64-v2 -std=gnu11 $opt -w -fwrapv -fno-strict-aliasing -DNDEBUG \
      -I$K/runtime/compat/include -I$G -I$K/runtime -I$K/runtime/x86 -I$K/runtime/glide -I$K/overlay -IShared/runtime -c "$s" -o "$o" || exit 255
  fi' _ {}
for o in $O/*.obj; do n=$(basename $o .obj).c; [ -f $G/$n ] || [ -f $S/$n ] || [ -f Shared/runtime/$n ] || [ $n = main.c ] || rm -f $o; done
[ -f $O/app.res ] || python3 -B -c "
import sys; sys.path.insert(0, '$K/win'); import install; install.resources('$O/app.res', '')"
lld-link -lldmingw -ERRORLIMIT:0 -NOLOGO -STACK:16777216 -BASE:5368709120 -BUILD-ID:NO -MACHINE:X64 -OPT:REF -SUBSYSTEM:WINDOWS \
  -ALTERNATENAME:__image_base__=__ImageBase -OUT:$D/toy2.exe $(ls $O/*.obj | grep -v /hook_) $O/app.res -start-lib $O/hook_*.obj -end-lib $K/lib/libpc_runtime.a $K/lib/libSDL3.dll.a $(sed "s|^|$K/cc/lib/|" $K/cc/lib/order.txt)
cp $K/bin/SDL3.dll $D/; ls -la $D/toy2.exe
