# Dracula: The Resurrection (PC, 2000) — Native Fix & Online Co-op

The original 2000 PC version of Dracula: The Resurrection, running on modern Windows with no dgVoodoo or other wrapper.
Our own `ddraw.dll`, placed next to the game's `Dracula.exe`, replaces DirectDraw: it draws the game with GDI in a window or borderless full screen at a steady 60 fps, adds real widescreen panoramas and online co-op for two players.
No game data is included: you install it into your own copy of the game.

| | |
|---|---|
| ![The title menu, player 2 joined](docs/title.png) | ![The Golden Krone, widescreen](docs/panorama.png) |
| ![The pause menu](docs/pause.png) | ![The co-op page](docs/coop.png) |

Features: no wrapper needed; window or borderless full screen, Alt+Enter, Alt+Tab and closing the window work; widescreen panoramas that show more to the sides (not stretched); online co-op for two players with a cursor each, where every choice is a vote; updates from a friend's PC with one click; a build without co-op that never uses the network.

## Install

Run `Dracula-Fix-Setup.exe`. Pick the game's folder (the one with `Dracula.exe`) and the build: with online co-op, or without it. Setup puts our `ddraw.dll` and `ddraw.ini` next to `Dracula.exe` and moves the files of other fixes (dgVoodoo: `DDraw.dll`, `D3D8.dll`, `D3D9.dll`, `D3DImm.dll`, `dgVoodoo.conf`, `dgVoodooCpl.exe`) into a `backup (before fix)` folder. **Uninstall the fix** in the Start menu puts them back.

Running setup again over an installed fix updates it and keeps your `ddraw.ini`. It is made for the English PC version from 2000 (`Dracula.exe` of 1,576,960 bytes); setup warns about another `Dracula.exe`, and for co-op both players need the same one.

The installer is built with Inno Setup: `ISCC release\installer\dracula.iss` (or `release/build.sh`).

## Play

Start `Dracula.exe` as usual (or **Dracula** in the Start menu).

| Key | Does |
|---|---|
| Mouse | Look around and click, as in the original |
| Esc or right click | Pause menu (New Game, Load, Save, Quit, Co-op) |
| Space | Skip a movie |
| Alt+Enter | Window / full screen |
| Alt+Tab | Switch away; the game pauses and lets go of the mouse |

`ddraw.ini` next to `Dracula.exe` (Start menu: **Settings (ddraw.ini)**) has the options:

| Setting | |
|---|---|
| `fullscreen` | 1 borderless full screen, 0 window |
| `widescreen` | 1 panoramas as wide as the monitor, other screens with a soft glow at the sides; 0 the original 4:3 |
| `scale` | window size as a multiple of 640x480 (0 = largest that fits) |
| `smooth` | 1 smooth scaling, 0 sharp pixels |
| `fps` | frame rate limit (60) |
| `mouse` | mouse speed in percent |
| `log` | 1 writes `ddraw.log` |
| `background` | 1 keeps running when another window is in front |

## Online co-op

> **Note:** the online co-op was an experiment, made for fun. Once it was done I left it as it is.

Two players on two PCs, each with the game and the fix (the co-op build). Player 1 plays as usual; player 2 has a cursor of their own (with a blue dot) on player 1's game.

1. Player 1 opens the pause menu, picks **Co-op**, then **Host a game** and **Start hosting**. The page shows this PC's address (the Radmin VPN or ZeroTier one first) with **Copy address**; **Another address** switches between the internet, VPN and home network addresses. Windows may ask to allow `Dracula.exe` through the firewall: allow it.
2. Player 2 opens **Co-op**, **Join a game**, pastes the address and picks **Connect**.
3. Join while both are on the menu; then player 1 starts a new game or loads a save. Player 1's saves are copied to player 2 when they join (player 2's own are kept in `co-op backup`).

- Every choice is a vote. Both pick the same hotspot: it happens. Different hotspots: one of the two is followed, and the screen says whose. Skipping a movie is a vote too (both press Space).
- Player 2: left click = vote, right click = agree with player 1, push the cursor against a screen edge to turn the view in a panorama.
- When player 1 opens the pause menu, both games go to it; closing it brings both back.
- Over the internet without a VPN, player 1 forwards TCP port 27500 on the router (the game asks the router by itself with UPnP when `[coop] upnp=1`).

## Updates

A friend who has a newer fix starts **Dracula Update Server (share the fix with friends)** from the Start menu and leaves its window open. When your game starts it asks their PC (the address you last joined for co-op, or `[update] server=` in `ddraw.ini`); if their fix differs from yours, the menu shows **A new Dracula Fix is ready - click here to update**. One click downloads it, checks it, puts it in place and starts the game again.

- The server shares the fix in the game folder's `Dracula Fix\files` (both builds), on TCP port 27501.
- The download is compared by size and CRC-32 before it replaces anything; the old `ddraw.dll` is renamed to `ddraw.old` and removed at the next start.
- `[update] check=0` turns it off. The build without co-op only asks when `[update] server=` is set.

## Build

Needs MSYS2 with the 32-bit toolchain (the game is 32-bit) and Inno Setup 6.

```
pacman -S --needed mingw-w64-i686-gcc python
sh ddraw/build.sh      # ddraw/ddraw.dll (co-op) and ddraw/ddraw_nocoop.dll
sh release/build.sh    # Dracula Update Server.exe and release/installer/Output/Dracula-Fix-Setup.exe
```

The setup and server icon is the game's own `Dracula.ico`: `release/build.sh` takes it from your game folder (`GAME=...`), so it is not in the repository.
`ddraw/coop_art.h` (the co-op texts in the menu's lettering) is made by `python ddraw/make_coop_art.py` from the Palace Script MT font that comes with Windows.

## How it is put together

| Part | What it is |
|---|---|
| `ddraw/ddraw.c` | DirectDraw replacement: surfaces in memory, the picture drawn with GDI, window and full screen, frame pacing, mouse remapping, Alt+Tab and closing; hooks a few of the game's imports (`GetCursorPos`, `SetCursorPos`, `CloseWindow`; the co-op build also the key and message reads) |
| `ddraw/widescreen.c` | Hooks `FNX_VR::Draw` in the game's `fnx_vr.dll` and renders panoramas wider than 640 pixels; the glow at the sides of still screens |
| `ddraw/coop.c`, `ddraw/net.c` | Online co-op: the Co-op page, votes, player 2's cursor, key and click replay to player 2's game, save copying, address finding (Radmin VPN, ZeroTier, UPnP) |
| `ddraw/coop_none.c` | Stubs for the build without co-op |
| `ddraw/update.c` | The update check, download and swap, and the line on the menu |
| `release/updater/server.c` | Dracula Update Server |
| `release/installer/dracula.iss` | The Windows installer |
| `release/files` | The `ddraw.ini` and read-me files that setup installs |

- The game is the PhoenixVR engine (4X Technologies): panoramas are a fixed centre cursor turning the view, still screens a free cursor. The co-op layer reads the game's current screen, hotspots and mouse from memory and drives the same input paths the game already reads.
- Player 1's game decides; player 2's game is sent player 1's keys and clicks and follows the same screens. Each event carries the screen it was made on, so a late one is never replayed on the wrong screen.
- An update replaces `ddraw.dll` while it is loaded: the running file can be renamed, so the new one takes its name and the game restarts itself with the same command line.

## Testing

Everything here runs on a hidden desktop with the sound muted, with copies of the game made of hard links (no disk space). The game opens its files with a path limit of 128 characters, so run the tests through a short path (for example a junction to this folder).

```
sh ddraw/test/run_test.sh [jitter ms] [cycles]   # two games linked over 127.0.0.1: New Game, Start / pause menu and back, several times, with network jitter
sh ddraw/test/update_test.sh                      # the update server shares build B; a game with build A updates itself, restarts and is up to date
sh ddraw/test/shots.sh                            # the pictures in docs/
sh release/installer/test_setup.sh                # silent install with co-op, again without co-op, uninstall; checks the backup and the kept settings
```

These test builds (`-DCOOP_TEST`) never read the real mouse and never capture it, and write `test:` lines to `ddraw.log`.

## Credits

Dracula: The Resurrection was made by Index+ and Canal+ Multimedia (2000) on 4X Technologies' PhoenixVR engine; the game belongs to its owners and nothing of it is in this repository. Window and widescreen code, co-op, updater and installer are ours. The installer is made with [Inno Setup](https://jrsoftware.org/isinfo.php).
