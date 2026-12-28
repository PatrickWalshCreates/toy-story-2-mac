#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Development build: tools/build.sh [--lift]   -> work/toy2/game.bin
# Translates the executable when it, the hooks or the lifter changed, then compiles only what is newer than its object.
set -euo pipefail
cd "$(dirname "$0")/../.."
W=work/toy2; S=Shared/games/toy2; K=work/kit; EXE=toy2.exe
mkdir -p "$W/gen" "$W/obj"
H=(); [ -f "$S/hooks.txt" ] && H=(--hooks "$S/hooks.txt")
if [ "${1:-}" = --lift ] || [ ! -f "$W/lifted" ] || [ "$W/game/$EXE" -nt "$W/lifted" ] || [ "$S/hooks.txt" -nt "$W/lifted" ] || [ Shared/recomp/x86scan.py -nt "$W/lifted" ] || [ Shared/recomp/x86lift.py -nt "$W/lifted" ]; then
  mkdir -p "$W/new"; rm -f "$W"/new/*
  PYTHONPATH="$K/recomp" python3 -B Shared/recomp/x86lift.py "$W/game/$EXE" "$W/new/rec.c" ${H[@]+"${H[@]}"}
  for f in "$W"/new/*; do cmp -s "$f" "$W/gen/${f##*/}" || cp "$f" "$W/gen/"; done   # unchanged files keep their objects
  for f in "$W"/gen/*; do n=${f##*/}; [ -f "$W/new/$n" ] || rm -f "$f" "$W/obj/${n%.c}.o"; done   # and what is no longer made goes
  touch "$W/lifted"
fi
export OBJ="$W/obj" GEN="$W/gen" K S
{ ls "$W"/gen/*.c "$K/runtime/win32/main.c" "$S"/*.c Shared/runtime/*.c 2>/dev/null || true; } | xargs -P 6 -I{} bash -c '
  s=$1; o=$OBJ/$(basename "${s%.c}").o; opt=-O2; [[ $s == "$GEN"/* ]] && opt=-O1
  if [ ! -f "$o" ] || [ "$s" -nt "$o" ] || { [[ $s != "$GEN"/* ]] && [ -n "$(find Shared "$GEN" -name "*.h" -newer "$o")" ]; }; then
    clang -arch arm64 -mmacosx-version-min=15.0 -std=gnu11 -g1 $opt -w -fwrapv -fno-strict-aliasing -DNDEBUG \
      -I"$GEN" -I"$K/runtime" -I"$K/runtime/x86" -I"$K/runtime/glide" -I"$K/overlay" -IShared/runtime -c "$s" -o "$o" || exit 255
  fi' _ {}
for o in "$W"/obj/*.o; do                            # objects whose source is gone go too
  n=$(basename "$o" .o).c
  [ -f "$W/gen/$n" ] || [ -f "$S/$n" ] || [ -f "Shared/runtime/$n" ] || [ "$n" = main.c ] || rm -f "$o"
done
clang++ -arch arm64 -mmacosx-version-min=15.0 -o "$W/game.bin" "$W"/obj/*.o "$K/lib/libpc_runtime.a" "$K/Frameworks/libSDL3.0.dylib" \
  -Wl,-rpath,"$PWD/$K/Frameworks" -lobjc -framework Foundation -framework AudioToolbox -framework CoreFoundation
echo built "$W/game.bin"
