#!/bin/sh
# Automatic co-op test on a hidden desktop (nothing shows on screen, sound muted):
# two games link over 127.0.0.1, the host starts a new game, presses Start and
# leaves the menu again, several times; see coop_test.inc. Result: the RESULT line.
#   ./run_test.sh [jitter ms] [cycles]
# The two game copies (test/run/host, test/run/join) are hard links to the clean
# game folder (no disk space); the game's paths must stay under 128 characters,
# so they live here, not in a temp folder.
set -e
cd "$(dirname "$0")"
PATH=/c/msys64/mingw32/bin:$PATH
JITTER=${1:-90}
CYCLES=${2:-8}
GAME="../../Dracula - The Resurrection (clean)"
gcc -O2 -Wall -Wno-unused-parameter -Wno-format-truncation -shared -static-libgcc -s -DCOOP_TEST \
    -o ddraw_test.dll ../ddraw.c ../coop.c ../widescreen.c ../net.c ../update.c mute.c ../ddraw.def -I.. \
    -ldxguid -lgdi32 -luser32 -lwinmm -lws2_32 -liphlpapi -lole32 -loleaut32
gcc -O2 -Wall -o hidden_run.exe hidden_run.c
for SIDE in host join; do
    if [ ! -f "run/$SIDE/Dracula.exe" ]; then
        powershell -NoProfile -Command "\$g = (Resolve-Path '$GAME').Path; \$t = Join-Path (Get-Location) 'run\\$SIDE';
            Get-ChildItem -File -Recurse \$g | Where-Object { \$_.Name -notlike '.~lock*' -and \$_.Name -notlike 'ddraw*' -and \$_.Name -notlike 'Saved_*' } | ForEach-Object {
                \$d = Join-Path \$t \$_.FullName.Substring(\$g.Length + 1); New-Item -ItemType Directory -Force (Split-Path \$d) | Out-Null;
                New-Item -ItemType HardLink -Path \$d -Target \$_.FullName | Out-Null }"
    fi
    cp ddraw_test.dll "run/$SIDE/ddraw.dll"
    printf '[ddraw]\r\nfullscreen=0\r\nscale=1\r\nwidescreen=1\r\nlog=1\r\nbackground=1\r\n[coop]\r\nupnp=0\r\n[test]\r\nrole=%s\r\njitter=%s\r\ncycles=%s\r\nholds=60,30,120,15\r\nshots=%s\r\n' \
        "$SIDE" "$JITTER" "$CYCLES" "${SHOTS:-0}" > "run/$SIDE/ddraw.ini"
    rm -f "run/$SIDE/ddraw.log" "run/$SIDE/test_done.txt" run/$SIDE/shot_*.bmp
done
./hidden_run.exe 300 "$(cygpath -w "$PWD/run/host/Dracula.exe")" "$(cygpath -w "$PWD/run/join/Dracula.exe")"
grep -a "PASS\|FAIL\|RESULT" run/host/ddraw.log || echo "no result (see run/host/ddraw.log)"
