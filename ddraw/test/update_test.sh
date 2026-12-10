#!/bin/sh
# Automatic updater test on a hidden desktop (nothing shows on screen, sound muted):
# "Dracula Update Server.exe" shares build B; a game copy with build A starts,
# finds the update on its menu, clicks it, downloads B, restarts with it, and the
# restarted game finds itself up to date. Checks that ddraw.dll is now B.
#   ./update_test.sh
set -e
cd "$(dirname "$0")"
PATH=/c/msys64/mingw32/bin:$PATH
GAME="../../Dracula - The Resurrection (clean)"
SRC="../ddraw.c ../coop.c ../widescreen.c ../net.c ../update.c mute.c ../ddraw.def -I.."
LIBS="-ldxguid -lgdi32 -luser32 -lwinmm -lws2_32 -liphlpapi -lole32 -loleaut32"
FLAGS="-O2 -Wall -Wno-unused-parameter -Wno-format-truncation -shared -static-libgcc -s -DCOOP_TEST"
gcc $FLAGS -o ddraw_test.dll $SRC $LIBS
gcc $FLAGS -DTEST_BUILD_B -o ddraw_test_b.dll $SRC $LIBS   # the same, but another file (another CRC)
cmp -s ddraw_test.dll ddraw_test_b.dll && { echo "builds A and B came out the same"; exit 1; }
gcc -O2 -Wall -o hidden_run.exe hidden_run.c
mkdir -p run/server/files
(cd ../../release/updater && windres server.rc -O coff -o server.res &&
 gcc -O2 -Wall -Wno-format-truncation -mwindows -o ../../ddraw/test/run/server/server.exe server.c server.res -lws2_32 -liphlpapi -s;
 rm -f server.res)
cp ddraw_test_b.dll run/server/files/ddraw.dll
cp ddraw_test_b.dll run/server/files/ddraw_nocoop.dll
if [ ! -f run/upd/Dracula.exe ]; then
    powershell -NoProfile -Command "\$g = (Resolve-Path '$GAME').Path; \$t = Join-Path (Get-Location) 'run\\upd';
        Get-ChildItem -File -Recurse \$g | Where-Object { \$_.Name -notlike '.~lock*' -and \$_.Name -notlike 'ddraw*' -and \$_.Name -notlike 'Saved_*' } | ForEach-Object {
            \$d = Join-Path \$t \$_.FullName.Substring(\$g.Length + 1); New-Item -ItemType Directory -Force (Split-Path \$d) | Out-Null;
            New-Item -ItemType HardLink -Path \$d -Target \$_.FullName | Out-Null }"
fi
cp ddraw_test.dll run/upd/ddraw.dll
printf '[ddraw]\r\nfullscreen=0\r\nscale=1\r\nlog=1\r\nbackground=1\r\n[update]\r\nserver=127.0.0.1\r\nport=27561\r\n[test]\r\nrole=update\r\n' > run/upd/ddraw.ini
rm -f run/upd/ddraw.log run/upd/test_done.txt run/upd/ddraw.old
./hidden_run.exe 120 "$(cygpath -w "$PWD/run/server/server.exe")::27561" "$(cygpath -w "$PWD/run/upd/Dracula.exe")"
grep -a "update" run/upd/ddraw.log || true
if cmp -s run/upd/ddraw.dll ddraw_test_b.dll && [ -f run/upd/test_done.txt ] && [ ! -f run/upd/ddraw.old ]; then
    echo "RESULT: PASS - the game downloaded the update, restarted with it, and is up to date"
else
    echo "RESULT: FAIL"
fi
