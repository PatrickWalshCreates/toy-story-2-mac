#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the Windows launcher's folder, on a Mac, into work/release/windows, and with NSIS (makensis) its setup program.
# Nothing from the game goes in. KIT is what tools/win_kit.py makes, WEBVIEW Microsoft's WebView2Loader.dll (BSD), as it lies in
# the program folder of "Need for Speed Classics" for Windows. The Mac launcher in work/release draws the icon.
set -euo pipefail
cd "$(dirname "$0")/../../.."
VERSION=0.1.1; NAME='Buzz Lightyear to the Rescue'; W=Shared/Launcher/win
export KIT="${KIT:-work/win/kit}"; WEBVIEW="${WEBVIEW:-work/win/WebView2Loader.dll}"
MAC="${MAC:-work/release/$NAME.app/Contents/MacOS/BuzzToTheRescue}"; LLVM="${LLVM:-/opt/homebrew/opt/llvm}"
out=work/release; mkdir -p "$out"; stage=$(mktemp -d "$out/stage.XXXXXX"); app="$stage/windows"; mkdir -p "$app/port/tools"
copy() { rsync -a --exclude __pycache__ --exclude .DS_Store "$@"; }
copy "$KIT" "$app/"; [ -d "$app/kit" ]
for part in games recomp runtime; do copy "Shared/$part" "$app/port/"; done
cp Shared/tools/iso9660.py "$app/port/tools/"; cp Shared/Launcher/discs.json "$app/port/"
cp Shared/Launcher/build_game.py $W/build_win.py "$WEBVIEW" "$app/"; copy $W/ui "$app/"
cp "$KIT/COPYING" "$app/LICENSE.txt"; cp Shared/NOTICE "$app/NOTICE.txt"
# A launcher whose build inputs differ from those of an installed game offers to update it.
build=$(cd "$app" && find port kit/recomp kit/lib build_game.py build_win.py -type f | LC_ALL=C sort | tr '\n' '\0' | xargs -0 shasum -a 256 | shasum -a 256 | cut -c1-12)
sed -i '' "1s/\"build\": \"[^\"]*\"/\"build\": \"$build\"/" "$app/port/discs.json"
"$MAC" --icon "$stage/icon.png"
for n in 16 20 24 32 40 48 64 128 256; do sips -z $n $n "$stage/icon.png" --out "$stage/$n.png" >/dev/null; done
python3 - "$stage" <<'P'
import struct, sys
from pathlib import Path
files = [(n, Path(sys.argv[1], f'{n}.png').read_bytes()) for n in (16, 20, 24, 32, 40, 48, 64, 128, 256)]
head, at = struct.pack('<HHH', 0, 1, len(files)), 6 + 16 * len(files)
for n, data in files:
    head += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(data), at)
    at += len(data)
Path(sys.argv[1], 'launcher.ico').write_bytes(head + b''.join(d for _, d in files))
P
cp $W/launcher.manifest "$stage/"
sed -e "s/VERSION_NUMBERS/${VERSION//./,},0/; s/VERSION_TEXT/\"$VERSION\"/" $W/launcher.rc >"$stage/launcher.rc"
(cd "$stage" && "$LLVM/bin/llvm-rc" /C 65001 /FO launcher.res launcher.rc)
$W/compile.sh "$app/$NAME.exe" windows $W/main.cpp "$stage/launcher.res"
# Fail if anything that looks like game data, or a path of this Mac, got in.
if find "$app" \( -iname '*.ngn' -o -iname '*.raw' -o -iname '*.anm' -o -iname '*.sav' -o -iname '*.bmp' -o -iname '*.wav' -o -iname '*.tga' -o -iname '*.iso' -o -iname 'rec_*.c' \) | grep .; then
  echo 'Game files in the package'; exit 1
fi
programs=$(find "$app" -iname '*.exe' | sed 's|.*/||' | LC_ALL=C sort | tr '\n' '|')
[ "$programs" = "$NAME.exe|python.exe|pythonw.exe|zig.exe|" ] || { echo "Programs in the package: $programs"; exit 1; }
if LC_ALL=C grep -rlaiF -e "Users/$USER" -e "Users\\$USER" "$app"; then echo 'A path of this Mac in these'; exit 1; fi
rm -rf "${out:?}/windows"; mv "$app" "$out/windows"
if command -v makensis >/dev/null; then
  cp $W/setup.nsi "$stage/"
  # in the C locale makensis on a Mac stops with bad_alloc
  LC_ALL=en_US.UTF-8 makensis -V2 "-DVERSION=$VERSION" "-DAPP=$PWD/$out/windows" "-DOUT=$PWD/$out/Toy-Story-2-Windows-Setup.exe" "$stage/setup.nsi"
  (cd "$out" && shasum -a 256 Toy-Story-2-Windows-Setup.exe | tee Toy-Story-2-Windows-Setup.exe.sha256; du -h Toy-Story-2-Windows-Setup.exe)
else echo 'no makensis: the folder only'; fi
rm -rf "${stage:?}"; du -sh "$out/windows"
