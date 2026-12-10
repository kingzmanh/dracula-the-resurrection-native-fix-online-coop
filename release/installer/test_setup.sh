#!/bin/sh
# Silent test of Dracula-Fix-Setup.exe on a copy of the game (hard links to the
# clean folder, with a fake dgVoodoo D3D8.dll and DDraw.dll): install with co-op,
# install again without co-op over it, uninstall. Nothing shows on screen.
cd "$(dirname "$0")"
GAME="../../Dracula - The Resurrection (clean)"
T=test_game
SETUP=Output/Dracula-Fix-Setup.exe
fail=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi; }
rm -rf $T
powershell -NoProfile -Command "\$g = (Resolve-Path '$GAME').Path; \$t = Join-Path (Get-Location) '$T';
    Get-ChildItem -File -Recurse \$g | Where-Object { \$_.Name -notlike 'ddraw*' -and \$_.Name -notlike 'Dracula Fix*' -and \$_.Name -notlike 'Saved_*' } | ForEach-Object {
        \$d = Join-Path \$t \$_.FullName.Substring(\$g.Length + 1); New-Item -ItemType Directory -Force (Split-Path \$d) | Out-Null;
        New-Item -ItemType HardLink -Path \$d -Target \$_.FullName | Out-Null }"
echo dgvoodoo > $T/D3D8.dll
echo dgvoodoo > $T/DDraw.dll
DIR=$(python -I -c "import os, sys; print(os.path.realpath(sys.argv[1]))" "$(cygpath -w "$PWD/$T")")   # the real path: setup does not follow the junction

./$SETUP //VERYSILENT //SUPPRESSMSGBOXES //CURRENTUSER //NORESTART "//DIR=$DIR" //TASKS=coop "//LOG=$(cygpath -w "$PWD/setup1.log")"
check "co-op build installed" "cmp -s $T/ddraw.dll ../files/ddraw.dll"
check "ddraw.ini installed" "[ -f $T/ddraw.ini ]"
check "README installed" "[ -f '$T/Dracula Fix README.txt' ]"
check "dgVoodoo D3D8.dll moved to the backup" "[ -f '$T/backup (before fix)/D3D8.dll' ] && [ ! -f $T/D3D8.dll ]"
check "old DDraw.dll moved to the backup" "grep -q dgvoodoo '$T/backup (before fix)/DDraw.dll'"
check "update server installed" "[ -f '$T/Dracula Fix/Dracula Update Server.exe' ] && cmp -s '$T/Dracula Fix/files/ddraw.dll' ../files/ddraw.dll"
echo "mouse=77" >> $T/ddraw.ini

./$SETUP //VERYSILENT //SUPPRESSMSGBOXES //CURRENTUSER //NORESTART "//DIR=$DIR" //TASKS=nocoop "//LOG=$(cygpath -w "$PWD/setup2.log")"
check "no-co-op build installed over it" "cmp -s $T/ddraw.dll ../files/ddraw_nocoop.dll"
check "ddraw.ini settings kept" "grep -q mouse=77 $T/ddraw.ini"
check "backup still holds the dgVoodoo DDraw.dll" "grep -q dgvoodoo '$T/backup (before fix)/DDraw.dll'"

UNINS=$(ls "$T/Dracula Fix"/unins*.exe | head -1)
"$DIR\\Dracula Fix\\$(basename "$UNINS")" //VERYSILENT //SUPPRESSMSGBOXES //NORESTART "//LOG=$(cygpath -w "$PWD/setup3.log")"
for i in $(seq 1 30); do [ -d "$T/Dracula Fix" ] || break; sleep 1; done   # it removes itself after it ends
check "uninstall: dgVoodoo files back" "grep -q dgvoodoo $T/DDraw.dll && [ -f $T/D3D8.dll ]"
check "uninstall: fix files gone" "[ ! -f $T/ddraw.ini ] && [ ! -f '$T/Dracula Fix README.txt' ] && [ ! -d '$T/Dracula Fix' ] && [ ! -d '$T/backup (before fix)' ]"
check "uninstall: game files kept" "[ -f $T/Dracula.exe ]"
[ $fail = 0 ] && echo "RESULT: PASS" || { echo "RESULT: FAIL (see setup1.log, setup2.log, setup3.log)"; exit 1; }
rm -rf $T setup1.log setup2.log setup3.log
