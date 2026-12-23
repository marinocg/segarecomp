Segarecomp
==========

Recompile Sega games to native code. Experimental.

Quick start
-----------
1. Extract this archive anywhere you can write to (do not run it from inside the archive).
2. Open Segarecomp (Segarecomp.exe on Windows, Segarecomp.app on macOS, ./Segarecomp on Linux).
3. Click "Add game" and drop your game files onto the window, or click "Choose files..." (several files at once are fine). Segarecomp inspects every file
   and shows a review (valid, needs a choice, already in your library, cannot be added); nothing is added until you decide. ROM files are added by
   reference and never modified or uploaded. ZIP archives (one ROM inside) are read without modification: the ROM is extracted into your local library.
4. Choose "Add & prepare" (or "Add only" and prepare later from the game's page), then "Play". Preparing a game builds its native program on this
   computer, one game at a time, and can be cancelled; the first one can take a few minutes, later launches are instant. Each game's page shows its
   real state, size and build details.

Nothing else needs to be installed: the C compiler (Zig, used only to compile the generated C) and SDL3
are included in this package.

Good to know
------------
* No ROMs are included. Use only software you are legally entitled to analyze.
* Compatibility is experimental. Sega Genesis / Mega Drive images and (baseline) Sega Master System images
  are supported, and many games will not translate or run correctly yet. A Master System cartridge's mapper cannot be
  detected: the launcher asks you to choose it (or reads a `<rom name>.mapper.json` file beside the ROM). "Compatibility unknown" means nothing is known about that ROM.
* Sega CD (experimental): "Add game" with the disc's CUE file, then choose your own BIOS image or, for a Japanese, US or European
  disc, the Segarecomp firmware (the project's own replacement; no BIOS file needed, experimental). Your files are referenced, never
  copied, and no Sega BIOS is part of this package. Choose Prepare and Segarecomp compiles a playable program from them on this
  computer (several minutes the first time; it can be cancelled). The build finds which code the disc loads by running the console from reset;
  code that does not exist verbatim on the disc (generated or decompressed at run time) is never guessed: the program stops there with a typed
  stop and the build says so. A program built elsewhere with the developer procedure (docs/product/sega-cd-play.md) can still be imported
  and is verified against your BIOS (or the Segarecomp firmware) and disc. Sega CD plays CD music, PCM, FM and PSG sound; the internal save RAM persists between sessions.
* Saturn (experimental): "Add game" with the disc as a CHD, CUE or ISO file and choose Prepare. A game needs a recompilation map, a small file
  that says where the game's code lies on the disc and holds none of it; Segarecomp looks for one beside the disc and in the official
  list, and tells you when there is none. The first game with a map is Magical Night Dreams: Cotton 2 (Japan). You are asked once for
  your own BIOS image, the exact version the map names. Default controls: arrow keys, Z/X/C = A/B/C, A/S/D = X/Y/Z, Q/W = L/R, Return = Start.
* Widescreen and game patches (Genesis, Master System and Sega CD; new since v0.7.0): in a game, Esc > Quick Settings or Video & Display has
  Widescreen Mode (Original, Extended Backgrounds, Enhanced Widescreen), Widescreen Width (4:3 to 16:9) and Side Presentation (Comfort,
  Borders, Raw Extension), saved per game. Support is reported honestly and is often "Partial": it never reveals game world the game did
  not draw. A game's page (Genesis) has a "Patches / Variants" card for .segapatch packages: a separate Patched version is built next to
  Vanilla and Vanilla is never modified. No game-specific patch is included in this package.
  SECURITY: a patch with a native provider is executable code and is NOT sandboxed. A hash shows a file is unchanged, not who wrote it
  or that it is safe. Install such a patch only from a source you trust and read the approval sheet. The SDK for writing one is in
  the sdk folder (see sdk/README.txt).
* In a game, Escape (or the gamepad Back button) opens the pause menu: Resume, Quick Settings, Video & Display (scaling,
  aspect, CRT presets), Controls (rebind keys and gamepad buttons, Player 1 and 2), Audio, System & Diagnostics (screenshot,
  and Reset for Master System) and Return to Launcher. F11 toggles fullscreen, F12 saves a screenshot of the game picture (source pixels, without effects or the widescreen extension), F3 cycles the performance overlay.
  Default controls (Genesis): arrow keys = D-pad, Z = A, X = B, C = C, Return = Start; Player 2: I/K/J/L, U = A, O = B,
  P = C, Right Shift = Start. Master System: arrow keys = D-pad, Z = button 1, X = button 2, P = the console's Pause button
  (distinct from the pause menu). Gamepads work too (South/East/West = A/B/C or buttons 1/2, Start).
  Settings > Appearance & Controls > Input diagnostics explains why a controller does not work. Nintendo Switch 2 controllers: USB only (Bluetooth
  is not supported by SDL's driver); on Windows the controller's USB interface must be usable by libusb (WinUSB), which
  Segarecomp never installs. Steam Input keeps working. Details: docs/testing/input-diagnostics.md in the source repository.
* Built games are cached per user, and your library (the list of games, covers, settings) is kept next to the cache:
    Windows: %LOCALAPPDATA%\Segarecomp\
    macOS:   ~/Library/Application Support/Segarecomp/
    Linux:   ~/.local/share/Segarecomp/
  The library lives in a `library` folder inside it (never cleaned by Storage). A ROM file you add is never copied there;
  a ROM extracted from a ZIP archive is kept in its `roms` folder. Clearing build caches, keeping metadata only or
  removing a game from the library does not delete those extracted copies.
  Use Storage to see what each game uses and to reclaim space safely; nothing is deleted without a confirmation that lists
  exactly what goes and what stays. "Cache folder" opens it.
* If a build fails open the game and choose "View logs"; the same text is in build.log inside the cache folder
  (games/<id>.failed/). Attach it to bug reports.
* Covers: Change cover picks a local image (PNG or JPEG). "Download cover (Libretro)" in a game's menu, or
  Settings > Metadata > "Download missing covers", fetches box art from Libretro's public thumbnails through
  this computer's curl, only when you ask; only the game's name is sent, never ROM data or hashes.
* On Windows keep the package path to characters in your system code page.
* macOS: the app is not notarized. On first launch use right-click > Open, or run
  xattr -dr com.apple.quarantine Segarecomp.app
* Linux: needs glibc 2.35 or newer (Ubuntu 22.04+, Debian 12+, Fedora 36+) and a graphical session (X11 or Wayland).
* WSL (Windows Subsystem for Linux): the launcher can run under WSLg, but WSLg does not ship a
  file-chooser service, so "Choose files..." will show an error ("The file picker could not be opened");
  it also does not bridge drag-and-drop from Windows Explorer into a WSLg window. This is a WSLg
  limitation, not specific to Segarecomp; native Linux, Windows and macOS are unaffected. As a
  workaround under WSL, use the bundled CLI directly: `bin/segarecomp build --rom <file> --output <dir>
  --cc toolchain/zig --cc-arg cc --cc-arg -target --cc-arg <your target> --runtime-dir runtime/platforms/genesis`,
  then run the produced `<dir>/game`.

Licenses and third-party notices are in the licenses folder (THIRD-PARTY-NOTICES.txt names every component, including Luau 0.746, the restricted scripting
VM used by `segarecomp mod build`; its license texts are Luau.txt and Lua.txt).
