# Plan and status

The goal: Jagged Alliance 2 (GOG build 4) as native code, built and installed
in one step on Windows 11, the way the Desperados and Commandos projects did
it; then the Mac port. This file is the state of that and what was learned.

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
the DirectDraw chain all work (below). Not yet checked by hand: sound
(Miles), the Smacker intro movie, clicking through the menus, a campaign,
save and load.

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

## The open bug: the callback trampoline's purge (investigating)

Starting a new game (real input — SendInput; the game reads the mouse and
keyboard through its own WH_MOUSE/WH_KEYBOARD hooks, so posted messages
never reach it) loads the game data and then crashes intermittently in
pcrecomp's `cb_tramp+0x54` (`runtime/native32/native32.c`): the Windows ->
guest callback's return-address shuffle does `pop [esp + ecx]` with a
garbage `ecx` (0x06D50198 instead of the window procedure's 0x10) and
writes off into nowhere. Both repro runs show it; plain menu runs do not.

Instrumented `cb_run` (this copy of pcrecomp) pinned the anomaly down:

    [cb] sub_00467B60 depth 1 purge 135791000 (before 075BFDEC esp 0F73FF88)

The guest window procedure `sub_00467B60` is entered on the guest stack
(`before` 0x075BFDEC) and returns with `g_esp` **130 MB away**
(0x0F73FF88 — another thread's region), so `purge = g_esp - before - 4`
comes out garbage. The same procedure also re-enters itself nested (depth
2-3, each of those fine, purge 16) through the message dispatch.
Suspected mechanism: `cb_run`'s guest-stack rebasing
(`g_esp = (at - 64) & ~15`) together with the machine lock given up
around `native32_peek_message` (the game pumps messages inside its window
procedure), which lets another thread's callback move the global `g_esp`
under it.

To fix (in order):

1. **Make the purge safe**: in `cb_run`, if `purge` is implausible
   (> 0x1000), fall back to the remembered per-address value or 16 (the
   window-procedure default) — turns the crash into correct behaviour for
   every stdcall-4 callback while the root cause is chased.
2. Then the root: keep `g_esp` per callback invocation across the
   `native32_peek_message` window (or don't rebase on nested callbacks).

Not yet reached because of this bug: playing a mission, saving and
loading. Not yet heard at all: Miles sound and the Smacker intro movie
(`INTRO\SplashScreen.smk`; the menu music `MUSIC\menumix1.wav` is looked
up).

## Lessons carried from the other projects

- From Desperados: turn an intermittent crash into a deterministic check of
  the subsystem it is in, then bisect that (`--native --lift-range`).
- From the Commandos Ammo Pack: seed the initializers the catalogue misses
  (`tools/seeds/`), or a skipped constructor leaves a global unbuilt and the
  run logs `ICALL: unresolved VA`.
