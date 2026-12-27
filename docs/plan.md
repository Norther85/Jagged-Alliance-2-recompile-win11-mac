# Plan and status

The goal: Jagged Alliance 2 (GOG build 4) as native code, built and installed
in one step on Windows 11, the way the Desperados and Commandos projects did
it; then the Mac port. Both now run to the first map (below). This file is the
state of that and what was learned.

## The game, identified (done)

`cd/setup_jagged_alliance_2_26614298_gog_v4_(80537).exe` (GOG game id
1207658696), unpacked with innoextract to `extract/gog/` (never run). The exe
is `ja2.exe`: v1.12 "Build 04.12.02", linked 2002-12-13, 32-bit MSVC with a
**static CRT** (no msvcrt import; HeapAlloc/TlsAlloc/etc. are the CRT's own),
ImageBase 0x00400000, GUI subsystem. Sections: `.text` RVA 0x1000 (~2.0 MB),
`.rdata`, `.data` (~3.9 MB), `.idata`, `.rsrc`, `.reloc` (160 KB — the image
is relocatable, but it is kept at its linked base anyway).

Imports (232 in 7 DLLs):

| DLL | n | what |
|---|---|---|
| KERNEL32 | 112 | file I/O, the profile APIs (`GetPrivateProfile*`), `GetVolumeInformationA`, `GetDriveTypeA`, `GetLogicalDriveStringsA`, WinMM-free timing via `GetTickCount`/`Sleep`; MSVC CRT support |
| USER32 | 31 | window, messages, `SetTimer`, `SetWindowsHookExA`, `mouse_event`, `ClipCursor`, `GetCursorPos` |
| DDRAW | 1 | `DirectDrawCreate` (everything else through the interface) |
| ADVAPI32 | 7 | `RegCreateKeyExA`/`RegOpenKeyExA`/`RegQueryValueExA`/`RegSetValueExA`/... |
| WINMM | 3 | `timeSetEvent`/`timeKillEvent`/`timeGetDevCaps` (the game's timers) |
| smackw32 | 11 | Smacker video (`_SmackOpen@12`, ...) — the DLL is in GOG's `__support\app\` |
| mss32 | 67 | Miles Sound System: samples, streams, 3D providers |

Data: `Data\*.slf` (30 SLF archives: Data, Maps, Sounds, Speech, Music, ...)
plus loose subfolders (`Data\BinaryData`, `Data\Tilecache`, ...). Config:
`Ja2.ini` (`[Ja2 Settings] CD=<letter>`), `Ja2.set`, `%s\sgp.ini`
(`[SGP] PIXEL_DEPTH`, default 16), `engine.ini`. GOG also ships
`ddraw.dll` (DDrawCompat, 2.8 MB) and `mss32.dll` (352 KB).

## What the game checks, and what the host answers (done)

Found by disassembling the exe (capstone over the mapped image):

1. **The CD** — `sub_00405460` ("ini_cd_check"): reads `..\Ja2.ini`
   `[Ja2 Settings] CD` (default `c`), builds `X:\`, and if `GetDriveTypeA`
   says DRIVE_CDROM takes it; else scans `GetLogicalDriveStringsA` for the
   first CD-ROM. `sub_0051FE50` ("is_game_cd") then opens
   `X:\DATA\{INTRO,LOADSCREENS,MAPS,NPC_SPEECH,SPEECH}.SLF` (table at
   0x00625890, 0x64 apart) and only a drive where **all five** open is the
   game's CD. The result is a data root at `0x00912680` (`X:\DATA\`, or `.`
   when nothing was found — the game still finds its files relative to its
   working directory first, `sub_00469050` tries the literal path then the
   data root). `sub_00405760` is the eject watcher: `GetVolumeInformationA`
   on the root (failure 0x15 = ERROR_NOT_READY is "ERROR: Ejected CD-ROM"),
   then the same SLF files must still open.

   The host: the game folder's own drive letter is told it is the CD
   (`GetDriveTypeA` shim), and paths on it (`X:\rest`) are read from the game
   folder — where the GOG release keeps the five SLFs in `Data\`. The eject
   watcher's `GetVolumeInformationA` sees the real volume and is happy.

2. **`..\Ja2.ini` / `..\Ja2.set`** — the game reads and writes them by that
   relative name from a working directory it changes often (SGP's file layer
   saves and restores the CWD around each operation). `GetPrivateProfile*`
   with a relative name resolves against the CWD (tested on this machine).
   The host maps those two basenames to the game folder's own files in the
   three profile APIs and in the file APIs.

3. **The registry** — `HKCU\Software\Wizardry8\Wizardry8key` (strings at
   0x00607FE8/0x00607FF4, copied to two buffers at startup; the SGP code is
   shared with Wizardry 8). The game creates and reads it itself; the GOG
   installer's `HKLM\SOFTWARE\Strategy First\Jagged Alliance 2\Install Path`
   is GOG's own bookkeeping — no string in the exe refers to it. The host
   serves the Wizardry8 subtree from `ja2.reg` (native32_registry); nothing
   touches the real registry.

4. **DDrawCompat** — GOG's `ddraw.dll` would shadow the system's, which
   native32 wraps. A bare `LoadLibraryA("ddraw.dll")` returns the module
   already loaded under that name (checked on this machine: a full-path
   preload wins over the search order), so the host loads the system's
   `ddraw.dll` by path first. `build.ps1` additionally sets GOG's aside as
   `ddraw.gog.dll` at install (-Restore puts it back).

5. **Color** — `sgp.ini` `PIXEL_DEPTH` defaults to 16 (`GetPrivateProfileIntA`
   at 0x0046808E, nDefault 0x10), so the game sets a 16-bit DirectDraw mode.
   The presenter's take_present converts 8/16/32-bit frames (the 8-bit case
   reads the surface's own palette through IDirectDrawPalette::GetEntries).

## The pipeline (done)

1. **rebase** (done): `ja2.exe` at 0x00400000, span 0x00400000-0x009E5000.
2. **catalog** (done): 15,823 functions (7 thunks, 3,758 leaves), **91.8%**
   of the code range (1,902,420 of 2,072,576 bytes), ~2.99 M instructions.
   No RTTI (built with it off — a normal result). `initterm.py` found the
   static CRT's initializer tables: `__xi` at 0x005FD008 (3 C initializers)
   and `__xc` at 0x005FD01C (1 C++ constructor, 0x005E9D9B) — the game
   initializes its engine explicitly in WinMain, so there are few.
3. **lift** (done): 15,823 functions in 40 files, **0 lift errors**, 13 catch
   resumes, 4 unimplemented instructions (`fnstenv`/`fldenv` 2 each — the
   MSVC CRT's x87 exception stubs, same as the Commandos projects), ~60 s.
4. **build** (done): `build\ja2.exe`, 129 MB, generated C at /Od. The game's
   own icon and version block (Sir-Tech Canada Ltd., 1.1.2.0) are in it
   (tools/resources.py; a VERSIONINFO statement — the resource compiler
   special-cases type 16 and will not take a prebuilt version blob as a
   file).
5. **dry run** (done): the exe maps `ja2.exe` at 0x00400000-0x009E5000 and
   binds **all 232 imports (205 native, 27 shimmed), 0 unresolved**. The
   registry serves its one subtree; the CD is the game's own drive; the
   system's ddraw.dll is the one loaded.

## Runs (first runs done)

The game **boots to the main menu** through the lifted code: the Sir-Tech
splash screen, then "START NEW GAME / CONTINUE SAVED GAME / PREFERENCES /
CREDITS / QUIT" with the cursor, at 640x480x16 through the presenter
(`--run --game game --watchdog 60 --shot`). 0 unresolved calls, 0 lift
errors, some 3,800 frames in 60 s. The CD check, the ini, the registry and
the DirectDraw chain all work (below). What was tried since is below.

### The flip chain (pcrecomp fix)

The first runs died in the game's own error path: "The integrity of the
game has been compromised". The cause was DirectDraw: the game creates its
primary as a flip chain (`DDSCAPS_PRIMARY|FLIP|COMPLEX`, one back buffer)
and calls `GetAttachedSurface` for the back buffer — native32's windowed
stand-in primary is one surface, which answered `DDERR_NOTFOUND`, and the
game gave up. Its shutdown then hit a second bug of its own (releasing
objects that were never made) and crashed on a NULL read — masking the real
error (the message never reached the MessageBox).

Fixed in pcrecomp's `runtime/native32/native32.c` (this project's copy):

- `ddw_create_primary` makes a stand-in **back buffer** beside the primary
  when the game's desc asks for a chain;
- `GetAttachedSurface` (a new vtable hook in `ddw_hook`) hands it out, in
  the caller's own interface version (the game asks through
  `IDirectDrawSurface2` and flips through the original v1 interface — the
  copy works with whichever version the back came back as);
- `Flip` on the stand-in copies the back buffer over the front (the two are
  unrelated surfaces, so the real Flip has nothing to move) and marks the
  frame drawn. A game with no chain is untouched: the copy is skipped.

The windowed stand-in's own notes had "ponytail: ... and flip chains" —
this is that gap.

### The black main menu (pcrecomp fix)

The menu came up black: only the buttons, the cursor and their rectangles
showed; the Arulco flag background, the JA2 logo and the copyright line were
missing. `--native` showed the same, so it was not a lift bug. What was
found, in order:

- the images load (`LOADSCREENS.SLF` opens by its plain name from `Data\`;
  `InitMainMenu` at 0x0040B300 returns early if an `AddVideoObject` fails,
  and it does not), and `RenderMainMenu` (0x0040B990) blits them into the
  frame buffer: a dump of the frame buffer surface held the whole menu;
- `ClearMainMenu` had already asked for a full refresh, so
  `RefreshScreen` (0x00452040) copied the frame buffer into the back buffer
  in full, flipped, then copied the primary back into the back buffer
  (`BltFast(back, primary)`, its way of keeping the two in step);
- a checksum of one background row at each flip: the back buffer had the
  picture at the flip, and the flip (a CPU copy onto the stand-in primary)
  put it on the front, but one frame later the back buffer was black again.
  The `BltFast` from the primary had copied black.

The stand-in primary was made in **video memory** (for Commandos, whose own
video-memory back buffer cannot `BltFast` to a system-memory one), while the
stand-in back buffer is in system memory; the blit from the video-memory
primary that the flip had filled by CPU did not see those pixels. Fixed in
`ddw_create_primary` (pcrecomp `runtime/native32/native32.c`, this
project's copy): when the game asks for a flip chain (FLIP|COMPLEX or a back
buffer count), the primary is made in system memory too, like the rest of the
chain. A game without a chain (Commandos) is unchanged. The menu now draws
in full, lifted and `--native`.

Bring-up tip from it: `build-trace\` (`BUILD_DIR=build-trace`,
`CMAKE_ARGS=-DJA2_TRACE=ON`, then `build.cmd`) is the build `--argtrace`,
`--firsthit` and `--poison` need. `--poison` on the dirty-region count
(0x00917180) and the full-refresh flag (0x00916EE5) is what found this one.

### Diagnostics left in

The host logs the redirected file calls, the ini reads and the volume calls
(`g_debug_files` in host.c), and native32 logs the first few stand-in
blits, unlocks, flips and GetAttachedSurface calls. They found the two
bugs above and stay for the next round; quiet them down before a release.

## Fixed on Windows (2026-12-27)

Tried by a script on a copy of the game (`--headless --control`), with pictures
looked at on the way: a new game to the laptop (5 of 5 without a fault), hiring Bull, the landing in Omerta, walking,
scrolling, the first fight up to aiming, saving during it, loading, back to the menu, and
quitting (6 of 6). The splash movie was seen moving in a visible window. Not checked: the
sound by ear, a whole fight, anything past the first map.

### A new game crashed at times: the callback's purge

`cb_tramp+0x54` popped a return address with a garbage purge: the window procedure
`sub_00467B60` came back with another thread's `g_esp`. `native32_peek_message` gave the
machine's lock up but left the thread's depth at 1, so a window procedure called from
inside `PeekMessageA` ran on the registers the sound's thread had left. It now goes
through `mach_release` and `mach_reacquire` (`native32.c`).

### Quitting after a map had been loaded crashed: the game's own bug

Fault in `mss32.dll` 0x21116429, from `AIL_release_sample_handle` in `sub_0046E030`. The
order at exit, traced: the Quit button's click starts a sample; `sub_005F9970` calls
`AIL_shutdown`, which frees every channel; then the sound manager stops and releases that
sample. The host leaves the early shutdown out (`shim_AIL_shutdown`); the sound manager
does one itself, in order, at 0x0046D9E9. It crashed each time before (2 of 2, and once
on 2026-12-19) and not since. Quitting from the menu with no map loaded never crashed.

### A whole core in the menu: the loop had no limit

5,500 passes a second and 96% of a core. The host now holds it to 100 pictures a second
(`native32_dd_fps`, `--fps N`), as on the Mac; the game's own clock is a 10 ms timer.
Of one core, with FSR on the graphics card: 11% while the user played, 18% on the map full
screen at 3440x1440 by a script. The generated C at /O2 (`-DPCRECOMP_GEN_OPT=ON`) is no better (13 and 14%, against 12 to 17%, all drawn by GDI). It took
several minutes to build, and one file (`recomp_0022.c`) most of that, so Windows stays
at /Od.

### No pointer in the F10 menu

The game hides Windows' pointer (`ShowCursor(FALSE)`, 0x00467F39) and its two hooks return
1 for every key and click, the menu's too. `present_win.c` now shows the pointer and frees
the clip while its menu is open, and sets `present_menu_open`; the host's hooks leave the
game out meanwhile. Checked with real keys (the pointer is there only while the menu is),
and by the user by hand.

### The map did not scroll in a window

The scroll (0x0041CFAA) wants the very last pixel (0 or 639, 0 or 479) of the place its
WH_MOUSE hook stored (0x00918E8E, 0x00918E64), and the hook hears nothing once the pointer
is out of the window. `shim_GetCursorPos` now stores the edge from there, while the game
has the focus. Checked with the real pointer, right and left, and by the user by hand.

### Closing the window crashed: the game's own bug

X or Alt+F4: fault in DirectDraw, from `sub_0045BEE0`. The window procedure shuts everything
down on WM_DESTROY (0x00467BE1), then the exit routine (`sub_00468000`) does it all again.
Full screen in 1999 had no X. `shim_DefWindowProcA` turns WM_CLOSE into the end of the main
loop (0x00912704), as Quit does. Clean from the map and from the main menu (1 of 1 each).

### The hidden tests had the wrong window

On the desktop of `--headless` Windows adds windows of its own to the process, and the host
took the first visible one ("UAC Input Indicator") for the game's. The picture then went to
one window after another and ended in GDI. It goes by the class now. A visible run never
had this. `present_d3d.c` makes a new swap chain when the window does change.

### The hidden test mode

`--headless` puts the game on a desktop nobody sees, with its sound off, and `--control`
gives its input straight to the game's two hooks. Two things to know: movies stand still
there (`SmackWait` always answers "not yet", also with `--native`; in a visible window they
play), and two copies at once need their own `.slf` files, because the game opens them
for itself alone (a hard link gives "Cannot init FONT file").

## The Mac port (runs)

`./build-mac.sh` makes `ja2-recomp/build-mac/Jagged Alliance 2.app`: the same
lifted C on pcrecomp's `win32hle` instead of `native32`, with
`ja2-recomp/mac/port.c` as the whole host. `cb_tramp` and the stand-in
DirectDraw surfaces are not in it, so neither were the bugs above.

### Checked, and how

On an Apple M4 with macOS 26, by a script that sent clicks and keys and whose
pictures were looked at (2026-12-27): the Sir-Tech splash and the intro movies,
the main menu with its music, the settings of a new game, the laptop, hiring a
mercenary (voice and subtitles), the landing in Omerta (A9), walking and
scrolling, the first turn-based fight (right button to aim, a shot fired: 9
rounds, then 8), saving, loading from the map and from the main menu, and a clean
quit. A recording of the sound has the shape of `MUSIC\MENUMIX1.WAV` (0.997 to
0.999) and does not clip. The save made on Windows is listed and is not touched:
the game's folder is only read, and what the game writes goes to its own folder
(`~/Library/Application Support/Jagged Alliance 2` for the app). Loading, walking,
the fight and saving were done again with the optimised build.

`build-mac.sh` was run in a new copy of the project with nothing but GOG's installer
in `cd/`: it unpacked, lifted, built, made the app, and its smoke test had every
import answered, sound and the right pictures. That took 12 minutes with `--quick`
on a network folder; signing the app is 3 of them there, because `codesign` reads
the game at about 5 MB/s from a network folder (reading the files beforehand does
not help).

The C lifted on the Mac is the C lifted on Windows: none of the 15,823 functions
differs, also with the lifter's changes from Commandos.

Not checked: anything past the first map, the end of the game, an Intel Mac.

### What the game asks for

- **Input**: only through its two hooks, set in `sub_0044D860`: `WH_KEYBOARD`
  0x0044D630 and `WH_MOUSE` 0x0044D690, which takes messages 0x200 to 0x205 but
  not 0x203 (a double click) and returns 1. `win32hle` had neither hook.
- **Start**: WinMain (`sub_00467EB0`) looks for a window of its own class
  (`FindWindowExA`), and with one it brings that to the front and ends. Then
  `PeekMessage`, or the game's loop `sub_00404080`.
- **Sound** (Miles 6.0f): `sub_0046D840` asks for 16 channels and for
  DirectSound; `sub_0046DA00` opens 44100/16/2 and reads
  `AIL_digital_configuration` (a name with "emulated" in it makes it use waveOut);
  `sub_0046E400` goes through the 3D providers and asks each for "EAX environment
  selection" (-1: it has none). `AILSOUNDINFO`, by `sub_0046D730`: format, data,
  length, rate, bits, channels, samples, block size, image. Dungeon Siege's
  `mss6.c`, where part of the Miles code comes from, has another order at +12 to
  +20: to be checked there.
- **Movies**: `sub_00528C30` gives `SmackOpen` a file handle, not a name
  (0xFF000: the archive's own handle, set to where the movie starts by
  `sub_0046B100`). `sub_00528A70` plays, `SmackGoto(smk, 0)` loops. The archive
  has eleven SMK2 movies, 640x480 at 15 pictures a second, the splash at 30.
- **Files**: each file is first looked for loose, up to three times, before the
  archives: `BINARYDATA\ITEMDESC.EDT` 702 times before the menu.
  `BINARYDATA\ja2bin.dat` is opened to read with `OPEN_ALWAYS`.
- **The hot functions**: `sub_0041B1B0` (RenderWorld) and `sub_004184D0`
  (RenderTiles); `sub_00452040` puts the picture on the screen.

### What was wrong on the way

- **"RUNTIME ERROR" after the splash**: `create_file` made a new, empty file for
  `OPEN_ALWAYS` in the folder the game writes to, and that hid the real
  `ja2bin.dat`. A file that is there is now opened.
- **7 s to the menu, now 4**: every lookup of a file that is not there went to
  the disk, here a network folder. `hle_path.c` now answers from its list of the
  folder, and looks again if the list is older than 2 s.
- **29 to 40% of a core, now 23%**: the lifted C was compiled with `-O0`, the
  toolkit's default. With `PCRECOMP_GEN_OPT` (on here), in a window at 100
  pictures a second, of one core:

  | | -O0 | -O2 | -O2 and fsr |
  |---|---|---|---|
  | main menu | 28.6% | 23.9% | |
  | the map, still | 34.7% | 25.0% | 23.2% |
  | the map, scrolling | 40.0% | 24.6% | |

  It costs time to build: 7 minutes for the 41 files, two at a time, where -O0
  takes one minute. clang needs up to 2 GB for one file, so the build runs one
  file for every 4 GB of memory; with a job for every core this Mac ran out of
  memory and then of disk. A run with no window has no pace and always takes a
  whole core: it says nothing about the load.

### The fsr scaling

The game draws 640x480 and nothing else. For a sharper window
`runtime/win32hle/screen_fsr.m` scales its picture with AMD's FSR 1 (MIT) in
Metal: under 1 ms of the graphics chip for 1440x1080, and no more of the
processor. It is what the Mac port starts with (`.scale` in `mac/port.c`).
Compared on pictures of the map, the panel and the load screen with sharp, smooth
and FSR in two steps (which overdoes the grain of the ground). It shows no more
of the map: a real higher resolution would mean patching the game's screens.
Windows has the same two shaders in HLSL (`runtime/present/present_d3d.c`,
`PRESENT_FSR`): in the F10 menu, on F12, and what the game starts with. `present_selftest`
checks it on the graphics card and on WARP; it costs no more than the other scalings. On
Linux (`present_sdl.c`) there is none, and it is drawn as sharp.

### The picture's settings

The Windows presenter has them on F10; the Mac had only F11 and F12, and no menu. Now, in
`apphost.c` and `menubar.m`, for every Mac port: the same menu on Cmd+comma (F10 is a Mac's
mute key) and in the top bar under Picture, with the scaling, vivid color (F9) and full
screen, all kept in `ja2.window`. Checked by a script in a real window, with keys as the
keyboard sends them: each acts once, in a window and in full screen, and the next start
has them. What it took:

- **The game stood still behind an open top-bar menu**: AppKit keeps the thread that
  opened it, and that thread had the machine. Its 10 ms timer ran 0 times in 3 s. The
  machine is now given up meanwhile: 300 times, as in play.
- **Ctrl+Cmd+F** is SDL's own menu item. A second one in our menu was a matter of luck, so
  ours has no shortcut; `screen.c` sees any change of full screen (the green button too),
  remembers it and takes the mouse back, which Ctrl+Cmd had let go.
- With Cmd held a key no longer reaches the game (Cmd+H was an H).
- Vivid works each 16-bit color out once: 0.1 ms a picture, not 0.6 (6% of a core).

### Changes in this copy of pcrecomp

For the other projects and for upstream:

- 46 files of `win32hle`, `macport` and the lifter are from the Commandos copy,
  the newest. `native32.c` and `eh32.c` were merged on Windows on 2026-12-27: Commandos'
  copy held all of this one's changes, so both are now the same as there.
- `present/present_d3d.c`, `present.c`, `present.h`: fsr, and a new window (above). For
  Commandos and the others too.
- `win32hle/mss.c`: 42 more Miles calls (samples with 3D, providers, waveOut,
  named files), and streams read with `pread`: two streams on one archive's
  handle moved each other's place. Commandos can have that too.
- `win32hle/smack.c`: Smacker, on ffmpeg.
- `win32hle/user32.c`: `WH_MOUSE` and `WH_KEYBOARD`, `ClipCursor`,
  `FindWindowExA`, `mouse_event`. `kernel32.c`: `VirtualLock`, `VirtualUnlock`.
- `win32hle/kernel32_ext.c`, `hle_path.c`: the two file changes above.
- `win32hle/screen_fsr.m`, `screen.c`: fsr. `menubar.m`, `apphost.c`, `screen.c`: the
  picture's settings above, and `--look`. In a `--control` file: `rclick X Y`,
  `shown FILE`, `press KEYS`, `bar MENU/ITEM`.
- `cmake/pcrecomp_gen.cmake`, `pcrecomp_hle.cmake`: the optimised build and its
  limit on jobs.
- `run_lift.py` (from Commandos) replaces only the C files that differ, so a lift
  that changes nothing compiles nothing.

### Later

- Play on by hand, past the first map, on both systems.
- A real higher resolution, as our own patches to the exe.
- Bugs of the original game: JA2 Stracciatella's changelog lists what it fixed
  ("Bugfix (vanilla)"). Its code cannot be copied here: the licence of the 2004
  source is not for commercial use, and this project's is MIT.

## Lessons carried from the other projects

- From Desperados: turn an intermittent crash into a deterministic check of
  the subsystem it is in, then bisect that (`--native --lift-range`).
- From the Commandos Ammo Pack: seed the initializers the catalogue misses
  (`tools/seeds/`), or a skipped constructor leaves a global unbuilt and the
  run logs `ICALL: unresolved VA`.
