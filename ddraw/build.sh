#!/bin/sh
# 32-bit ddraw.dll for the game (MSYS2 mingw32 gcc), in two builds:
#   ddraw.dll        with online co-op
#   ddraw_nocoop.dll without it (coop_none.c in place of coop.c and net.c)
# both with update.c (updates from a friend's PC running Dracula Update Server)
set -e
cd "$(dirname "$0")"
PATH=/c/msys64/mingw32/bin:$PATH
FLAGS="-O2 -Wall -Wno-unused-parameter -Wno-format-truncation -shared -static-libgcc -s"
gcc $FLAGS -o ddraw.dll ddraw.c coop.c widescreen.c net.c update.c ddraw.def \
    -ldxguid -lgdi32 -luser32 -lwinmm -lws2_32 -liphlpapi -lole32 -loleaut32
gcc $FLAGS -DNO_COOP -o ddraw_nocoop.dll ddraw.c coop_none.c widescreen.c update.c ddraw.def \
    -ldxguid -lgdi32 -luser32 -lwinmm -lws2_32
echo built ddraw.dll and ddraw_nocoop.dll
