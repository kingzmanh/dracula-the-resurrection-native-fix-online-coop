Dracula: Resurrection (PC, 2000) - Native Fix & Online Co-op  v1.0
==================================================================

What it does
------------
- Runs the original 2000 PC version on modern Windows with no dgVoodoo or
  other wrapper: our own ddraw.dll shows the game in a window or borderless
  full screen, at a steady 60 fps.
- Widescreen: panoramas show more to the left and right (real extra view,
  not stretched); other screens get a soft glow at the sides.
- Alt+Tab, Alt+Enter (window / full screen) and closing the window work.
- Online co-op for two players: player 1 hosts and plays as usual, player 2
  joins from another PC with a cursor of their own (blue dot). Every choice
  is a vote: same choice -> it happens; different choices -> one of the two
  is followed. Skipping a movie is a vote too (both press Space).

You need your own copy of the game (the English PC version of
"Dracula: Resurrection" from 2000).


Install
-------
Run "Dracula-Fix-Setup.exe", pick the game's folder (the one with
Dracula.exe) and with or without online co-op. It puts our ddraw.dll and
ddraw.ini next to Dracula.exe, and moves any old wrapper (dgVoodoo: D3D8.dll,
D3D9.dll, D3DImm.dll, DDraw.dll, dgVoodoo.conf, dgVoodooCpl.exe) into a
"backup (before fix)" folder. "Uninstall the fix" in the Start menu (or
Windows' Installed apps) puts it back. Running setup again over an
installed fix updates it and keeps your ddraw.ini.


Playing together
----------------
Right click in the game for the pause menu, then "Co-op" (under Quit).

Player 1: Host a game -> Start hosting. Send player 2 the address shown
          (Copy address). "Another address" switches between your internet,
          VPN and home network addresses.
Player 2: Join a game -> paste the address -> Connect.

Join while both of you are in the pause menu, then player 1 loads a save or
starts a new game; player 1's saves are copied to player 2 when they join
(player 2's own are kept in "co-op backup").

Player 2: left click = vote, right click = agree with player 1, push the
cursor against a screen edge to turn the view, Space in a movie = vote to skip.

If player 2 can't reach you over the internet: forward the port (27500, TCP)
on your router, or both use a free VPN such as Radmin VPN or ZeroTier and
give that address. Windows may ask to allow Dracula.exe through the firewall
the first time you host: allow it.


Updates
-------
When a friend with a newer version of this fix runs "Dracula Update Server",
your game asks their PC when it starts; if their fix is different, the
menu shows "A new Dracula Fix is ready - click here to update" at the top.
One click downloads it, puts it in place and starts the game again.
The game asks the PC you last joined for co-op, or the one set as
[update] server= in ddraw.ini.

To share your fix: start "Dracula Update Server (share the fix with
friends)" from the Start menu and leave it open. It sends the fix in the
game folder's "Dracula Fix\files" (port 27501, TCP).


Settings
--------
ddraw.ini (open with Notepad): full screen or window, widescreen, smooth or
sharp scaling, frame rate, mouse speed, co-op port, update server.
