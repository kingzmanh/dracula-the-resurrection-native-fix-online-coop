#!/bin/sh
# Builds the release from ../ddraw (run ../ddraw/build.sh first):
#   "Dracula Update Server.exe"              for your PC: shares files/ with friends' games (updater)
#   installer/Output/Dracula-Fix-Setup.exe   the installer (Inno Setup 6), with both builds
#                                            and the update server inside
# The setup and server icon is the game's own Dracula.ico, taken from your game
# folder (GAME=..., default: the game copy next to this project); it is not in the repo.
set -e
cd "$(dirname "$0")"
PATH=/c/msys64/mingw32/bin:$PATH
GAME=${GAME:-"../Dracula - The Resurrection (clean)"}
cp "$GAME/Dracula.ico" installer/Dracula.ico
cp ../ddraw/ddraw.dll files/ddraw.dll
cp ../ddraw/ddraw_nocoop.dll files/ddraw_nocoop.dll
cd updater
windres server.rc -O coff -o server.res
gcc -O2 -Wall -Wno-format-truncation -mwindows -o "../Dracula Update Server.exe" server.c server.res -lws2_32 -liphlpapi -s
rm -f server.res
cd ../installer
"$LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe" //Q dracula.iss
echo built "installer/Output/Dracula-Fix-Setup.exe"
