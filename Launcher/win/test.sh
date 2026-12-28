#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# End-to-end test on a PC, in Git Bash: test.sh <launcher's folder> <disc.iso>. Uses a throwaway folder, opens windows briefly.
# (test_mac.sh tests refusing bad images.)
set -u
app=$(realpath "$1"); iso=$(realpath "$2"); T=$(mktemp -d); mkdir "$T/Zoë’s PC"; L="$app/Buzz Lightyear to the Rescue.exe"
fail=0; check() { if eval "$2"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi; }
support="$T/Zoë’s PC/Toy Story 2 Buzz Lightyear"; G="$support/Game"; logs="$support/logs"; log="$support/Toy Story 2/logs/game.log"
export LOCALAPPDATA="$(cygpath -w "$T/Zoë’s PC")" NFSPC_MUTE=1; mkdir -p "$logs"; printf '[launcher]\r\nsound=0\r\n' >"$support/launcher.ini"
# Only this test's processes: programs under $T, and the launcher that is started here.
ps_() { powershell -NoProfile -Command "Get-Process | Where-Object { \$_.Path -and ((\$_.Path.StartsWith('$(cygpath -w "$T")') -and \$_.Name -eq 'Toy Story 2') -or (\$_.Path -eq '$(cygpath -w "$L")' -and '$1' -eq 'all')) } | $2"; }
playing() { [[ -n "$(ps_ game 'ForEach-Object Id')" ]]; }
stop() { ps_ all 'Stop-Process -Force'; }
until_() { local n=$(($2*4)); for ((i=0;i<n;i++)); do grep -aq "$1" "$logs/launcher.log" 2>/dev/null && return 0; sleep .25; done; return 1; }

SECONDS=0; "$L" --build "$(cygpath -w "$iso")" & until_ '[0-9] ready' 400; took=$SECONDS
check "built from the disc image in ${took}s" '[[ -x "$G/Toy Story 2.exe" && -f "$G/build.txt" ]]'
sleep 1; check 'the build folder is gone' '[[ ! -e "$support/Build" ]]'; stop; sleep 1

NFSPC_SECONDS=14 "$L" --play & pid=$!; until_ closed 20 || stop; wait $pid
check 'the launcher closes and the game goes on' 'playing'
for ((i=0;i<30;i++)); do playing || break; sleep 1; done
check 'the game ends on its own, and nothing comes back' '! playing && [[ -z "$(ps_ all "ForEach-Object Id")" ]] && grep -aq "frames presented" "$log" && ! grep -aq fatal "$log"'
stop

TOY2_SELFTEST=1 "$L" --play & until_ problem 20
check 'a crash is explained' 'grep -aq "stopped unexpectedly" "$logs/launcher.log"'; stop; sleep 1

before=$(stat -c %i "$G/Toy Story 2.exe"); rm -f "$logs/launcher.log"; "$L" --build "$(cygpath -w "$iso")" & until_ building 20; sleep 6; stop; sleep 2
check 'an interrupted rebuild keeps the game' '[[ $(stat -c %i "$G/Toy Story 2.exe") == '"$before"' ]]'
"$L" & until_ 'page ready' 20; sleep 1; check 'and the next start clears up after it' '[[ ! -e "$support/Build" ]]'; stop
echo "files kept in $T"; exit $fail
