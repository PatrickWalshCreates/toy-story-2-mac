#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Tests the building part of work/release/windows on a Mac under Wine: test_mac.sh <disc.iso>. WINE is a script or program that
# runs its arguments under Wine. The launcher's window needs WebView2, so test.sh tests that, on a PC.
set -u
iso="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; cd "$(dirname "$0")/../../.."
WINE="${WINE:-work/win/wine.sh}"; A=$PWD/work/release/windows; T=$(mktemp -d "$PWD/work/win/test.XXXXXX"); P="$T/Zoë’s PC"; mkdir -p "$T/bad" "$P"
fail=0; check() { if eval "$2"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi; }
build() { "$WINE" "$A/kit/python/python.exe" -X utf8 -u "Z:$A/build_win.py" "Z:$A" "Z:$1" "Z:$2/Build" "Z:$2/Game" "Z:$2/toy2.bmp" >"$2/log" 2>&1; }
python3 - "$iso" "$T/bad" <<'E2'
import os, sys; sys.path.insert(0, 'Shared/tools')
from iso9660 import Disc
from pathlib import Path
iso, bad = sys.argv[1], Path(sys.argv[2])
for n in ('noise', 'short', 'scratched', 'release'):
    (bad / n).mkdir()
(bad / 'noise.iso').write_bytes(os.urandom(3000000))
data = bytearray(Path(iso).read_bytes())
(bad / 'short.iso').write_bytes(data[:60000000])
disc = Disc(iso)
def spoil(name, file, by):
    at = data.find(disc.read(file)[:4096]); assert at > 0
    was = data[at + by:at + by + 7]; data[at + by:at + by + 7] = b'another'
    (bad / name).write_bytes(data); data[at + by:at + by + 7] = was
spoil('release.iso', 'setup/toy2/hd/toy2.exe', 500000)
spoil('scratched.iso', 'setup/toy2/cd/audio/alley.wav', 200000)
E2
SECONDS=0; for b in noise short scratched release; do build "$T/bad/$b.iso" "$T/bad/$b" & done; build "$iso" "$P"; took=$SECONDS; wait
G="$P/Game"
check "the game is built from the disc image in ${took}s" '[ -f "$G/Toy Story 2.exe" ] && [ -f "$G/SDL3.dll" ] && [ -f "$G/build.txt" ] && grep -q "^P 100" "$P/log"'
check 'the build folder is gone' '[ ! -e "$P/Build" ]'
check 'noise is refused with an explanation' 'grep -q "^E This isn" "$T/bad/noise/log"'
check 'a cut-off image is refused with an explanation' 'grep -q "^E This" "$T/bad/short/log"'
check 'a scratched image is refused with an explanation' 'grep -q "^E 1 of the game" "$T/bad/scratched/log"'
check 'another release is refused with an explanation' 'grep -q "^E This is a different release" "$T/bad/release/log"'
check 'nothing is left of the refused ones' '! ls -d "$T"/bad/*/Game >/dev/null 2>&1'
LOCALAPPDATA="Z:$P" NFSPC_HEADLESS=1 NFSPC_LOG_STDERR=1 NFSPC_SECONDS=12 TOY2_LEVEL=1 TOY2_SMALL=1 NFSPC_SAVE_DIR="Z:$P/save" \
  NFSPC_SHOT_AT=11 NFSPC_SHOT="Z:$P/shot.ppm" "$WINE" "$G/Toy Story 2.exe" >"$P/game.log" 2>&1; rc=$?
check 'the built game runs and ends by itself' '[ $rc = 0 ] && grep -q "frames presented" "$P/game.log" && ! grep -q fatal "$P/game.log" && [ -s "$P/shot.ppm" ]'
TOY2_SELFTEST=1 NFSPC_LOG_STDERR=1 "$WINE" "$G/Toy Story 2.exe" >"$P/crash.log" 2>&1; rc=$?
check 'a crash is written to the log and leaves an exit code' '[ $rc -gt 1 ] && grep -q "crash. fatal error" "$P/crash.log"'
rm -rf "$T/bad"; echo "files kept in $T"; exit $fail
