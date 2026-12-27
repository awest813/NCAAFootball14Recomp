NCAA Football 14 Recompiled
===========================

This is a native Windows build of the game's own code. It contains no game
content: you need your own NCAA Football 14 disc image (.iso), which the
launcher extracts on first run.

Running
-------
1. Extract this folder anywhere and double-click ncaafootball14.exe.
2. Windows may show "Windows protected your PC". This build is not code-signed;
   click More info, then Run anyway. Only download from the project's Releases
   page, and compare the SHA-256 published beside the zip if in doubt.
3. The launcher asks for the disc image (or extracted game folder), then offers
   College Football Revamped if you have its files. Use the cards to pick
   resolution scale (1x-7x), FidelityFX CAS/FSR sharpening, and fullscreen.
   Press Enter (or A on a controller) to play, Esc (or B) to quit, and F3
   in-game to toggle the FPS and frame-time HUD.

Where things live
-----------------
Game files, config, logs and mods are kept in
  %LOCALAPPDATA%\ncaafootball14
Nothing is written beside the executable. To make a portable install instead,
put a file named ncaafootball14.toml next to ncaafootball14.exe.

Requirements
------------
64-bit Windows 10 or newer, a Direct3D 12 or Vulkan capable GPU, and a
processor with SSE4.2 (any Intel since 2008, any AMD since 2011). The
Visual C++ runtime DLLs it needs are included in this folder.
