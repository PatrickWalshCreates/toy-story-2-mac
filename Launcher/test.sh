#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# End-to-end test of work/release: ./test.sh <disc.iso>. Uses a throwaway home folder, opens windows briefly.
set -u
iso="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; cd "$(dirname "$0")/../.."
T=$(cd "$(mktemp -d "${TMPDIR:-/tmp}/toy2.XXXXXX")" && pwd); mkdir "$T/home" "$T/volume" "$T/bad"
fail=0; check() { if eval "$2"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi; }
cp work/release/Toy-Story-2-Mac.dmg "$T/d.dmg"
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$T/volume" "$T/d.dmg" || { echo 'cannot mount'; exit 1; }
A="$T/volume/Buzz Lightyear to the Rescue.app"; R="$A/Contents/Resources"; L="$A/Contents/MacOS/BuzzToTheRescue"
home="$T/home/Library/Application Support"; title="Toy Story 2"
G="$home/Buzz Lightyear to the Rescue/Games/$title.app"; log="$home/$title/logs/game.log"
run() { env HOME="$T/home" CFFIXED_USER_HOME="$T/home" TOY2_TRACE=1 NFSPC_MUTE=1 "$@" 2>>"$T/trace" & pid=$!; }
until_in() { for ((i = 0; i < $3 * 4; i++)); do grep -q "$2" "$1" 2>/dev/null && return 0; sleep .25; done; return 1; }
gone() { for ((i = 0; i < $2 * 4; i++)); do kill -0 "$1" 2>/dev/null || return 0; sleep .25; done; return 1; }
playing() { pgrep -f "$T/home/.*/MacOS/toy2" >/dev/null; }
builder() { /usr/bin/python3 -E -s -B "$R/build_game.py" "$R" "$T/bad/$1.iso" "$T/bad/$1" "$T/bad/$1.games" >"$T/bad/$1.log" 2>&1; }

# Bad images, while the real build runs.
head -c 3000000 /dev/urandom >"$T/bad/noise.iso"; head -c 60000000 "$iso" >"$T/bad/short.iso"
python3 - "$iso" "$T/bad" <<'P'
import sys; sys.path.insert(0, 'Shared/tools')
from iso9660 import Disc
from pathlib import Path
data = bytearray(Path(sys.argv[1]).read_bytes())
at = data.find(Disc(sys.argv[1]).read('setup/toy2/hd/toy2.exe')[:4096]); assert at > 0
changed = bytearray(data); changed[at + 500000:at + 500007] = b'another'
Path(sys.argv[2], 'release.iso').write_bytes(changed)
at = data.find(Disc(sys.argv[1]).read('setup/toy2/cd/audio/alley.wav')[:4096]); assert at > 0
data[at + 200000:at + 200007] = b'scratch'
Path(sys.argv[2], 'scratched.iso').write_bytes(data)
P
: >"$T/trace"; SECONDS=0; run "$L" --build "$iso"
for b in noise short scratched release; do builder $b & done
until_in "$T/trace" 'launcher\] ready' 240; took=$SECONDS
check "the game is built from the disc image in ${took}s" '[[ -x "$G/Contents/MacOS/toy2" ]] && codesign --verify "$G"'
kill $pid; wait
check 'the build folder is gone' '[[ ! -e "$home/Buzz Lightyear to the Rescue/Build" ]]'
check 'noise is refused with an explanation' 'grep -q "^E This isn" "$T/bad/noise.log"'
check 'a cut-off image is refused with an explanation' 'grep -q "^E This" "$T/bad/short.log"'
check 'a scratched image is refused with an explanation' 'grep -q "^E 1 of the game" "$T/bad/scratched.log"'
check 'another release is refused with an explanation' 'grep -q "^E This is a different release" "$T/bad/release.log"'

# The game starts, the launcher closes, and the game ends by itself.
: >"$T/trace"; run env NFSPC_SECONDS=14 "$L" --play toy2
until_in "$T/trace" 'launcher\] closed' 20; gone $pid 5
check 'the launcher closes and the game goes on' 'playing && [[ -s "$log" ]]'
for ((i = 0; i < 100; i++)); do playing || break; sleep .25; done
check 'the game ends on its own, and nothing comes back' '! playing && ! pgrep -f "$A/Contents/MacOS" >/dev/null && ! grep -q fatal "$log" && grep -q "frames presented" "$log"'

# A crash after the launcher has closed. The game turns into the launcher, whose trace is then in the game's log.
: >"$T/trace"; run "$L" --play toy2; until_in "$T/trace" closed 20; gone $pid 5; pkill -SEGV -f "$T/home/.*/MacOS/toy2"
until_in "$log" 'launcher\] problem' 20
check 'a crash reopens the launcher' 'pgrep -f "$A/Contents/MacOS/.*--crashed" >/dev/null && grep -q "stopped unexpectedly" "$log" && [[ -s "${log%/*}/last-crash.log" ]]'
pkill -f "$A/Contents/MacOS/.*--crashed"

# Cancelling a rebuild keeps the working game.
before=$(stat -f %i "$G"); : >"$T/trace"; run "$L" --build "$iso"; until_in "$T/trace" building 20; sleep 5; kill $pid; wait $pid 2>/dev/null
check 'an interrupted rebuild keeps the game' '[[ $(stat -f %i "$G") == "$before" ]] && codesign --verify "$G"'
sleep 2; hdiutil detach -quiet "$T/volume" || hdiutil detach -quiet -force "$T/volume"
echo "files kept in $T"; exit $fail
