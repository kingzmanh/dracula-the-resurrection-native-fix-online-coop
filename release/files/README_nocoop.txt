Dracula: Resurrection (PC, 2000) - Native Fix  v1.0 (single player)
===================================================================

What it does
------------
- Runs the original 2000 PC version on modern Windows with no dgVoodoo or
  other wrapper: our own ddraw.dll shows the game in a window or borderless
  full screen, at a steady 60 fps.
- Widescreen: panoramas show more to the left and right (real extra view,
  not stretched); other screens get a soft glow at the sides.
- Alt+Tab, Alt+Enter (window / full screen) and closing the window work.

This is the build without online co-op: nothing is added to the game's menu
and it never uses the network (unless you set an update server, see
Updates). The "with co-op" build has the same fixes plus online play for two.

You need your own copy of the game (the English PC version of
"Dracula: Resurrection" from 2000).


Install
-------
Run "Dracula-Fix-Setup.exe", pick the game's folder (the one with
Dracula.exe) and "Without co-op". It puts our ddraw.dll and ddraw.ini next
to Dracula.exe, and moves any old wrapper (dgVoodoo: D3D8.dll, D3D9.dll,
D3DImm.dll, DDraw.dll, dgVoodoo.conf, dgVoodooCpl.exe) into a
"backup (before fix)" folder. "Uninstall the fix" in the Start menu (or
Windows' Installed apps) puts it back.


Updates
-------
When a friend with a newer version of this fix runs "Dracula Update Server",
your game asks their PC when it starts; if their fix is different, the
menu shows "A new Dracula Fix is ready - click here to update" at the top.
One click downloads it, puts it in place and starts the game again.
For that, put their address in ddraw.ini as [update] server= (empty: the
game never asks anyone).

To share your fix: start "Dracula Update Server (share the fix with
friends)" from the Start menu and leave it open. It sends the fix in the
game folder's "Dracula Fix\files" (port 27501, TCP).


Settings
--------
ddraw.ini (open with Notepad): full screen or window, widescreen, smooth or
sharp scaling, frame rate, mouse speed, update server.
