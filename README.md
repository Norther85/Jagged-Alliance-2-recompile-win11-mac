# Jagged Alliance 2 — static recompilation

Jagged Alliance 2 (Sir-Tech Canada, 1999; Strategy First's v1.12, the one GOG
sells) **statically recompiled to C**, so it runs as native code on Windows 11
and on Macs. One script checks what the build needs and recompiles the game from
your copy: on Windows it puts the recompiled exe in place of the original, on a
Mac it makes an app.

It is built the way the Desperados and Commandos recompilations were: the same
toolkit ([sp00nznet/pcrecomp](https://github.com/sp00nznet/pcrecomp), MIT,
kept in `pcrecomp/`), the same one-step build (`build.ps1`, on a Mac
`build-mac.sh`), and a small host
that stands in for what the game expects of a 1999 PC: its CD, its ini files
and its registry key.

> **No game files are included, and none are downloaded for you.** You need
> your own copy. The recompiled C is generated on your machine from your copy
> and stays there: it is gitignored, like the game itself.

Both on a Mac, drawn smooth with FSR; Windows draws them the same way:

| The main menu, with the picture's settings open | The first map |
|---|---|
| ![The main menu with the small settings menu: scaling, vivid color, full screen](docs/screenshots/mac-menu.jpg) | ![Bull beside a sandbag nest in Omerta, sector A9](docs/screenshots/mac-game.jpg) |

## Status

| | Status |
|---|---|
| Game exe identified | `ja2.exe`, GOG build 4 (game id 1207658696), v1.12 "Build 04.12.02", linked 2002-12-13, MSVC with a static CRT, DirectDraw |
| Recompiled to C | 15,823 functions, **0 lift errors**, 91.8% of the code range (40 files) |
| **Mac** | **runs**: movies, menus, music and voices, hiring, the first map, a turn-based fight, saving and loading, all tried by a script on an M4. Not played further than the first map yet |
| **Windows** | builds, installs and restores (`build.ps1`), and **runs**: menus, a new game, hiring, the first map, scrolling, the start of a turn-based fight, saving, loading and a clean quit, all tried by a script; the opening movie was seen to play. Played by hand too: the F10 menu and scrolling the map in a window. Sound was not listened to. Not played further than the first map yet |
| Picture | the game draws at 640x480 (16-bit), scaled to the window. A small menu over the game (Cmd+comma on a Mac, F10 on Windows) has the scaling, a vivid color and full screen. It is drawn smooth with AMD's FSR 1; more of the map is not shown |
| Speed on Windows | held to 100 passes a second; 11 to 18% of one processor core with FSR (on a PC with an RTX 5070) |

## Which version of the game

The **GOG release**, installer `setup_jagged_alliance_2_26614298_gog_v4_(80537).exe`
(game id 1207658696). Its exe is `ja2.exe` (2,748,447 bytes, linked 2002-12-13,
32-bit), beside `mss32.dll` (Miles Sound System), `Smackw32.dll` (Smacker
video), GOG's `ddraw.dll` (DDrawCompat) and the `Data\` folder of SLF
archives. Other builds need `-AllowUnknownExe`, and `src/runtime/host.c`
checked: the addresses in it are this exe's.

## Build and play on a Mac

For Macs with Apple silicon, with about 4 GB free. Tested on an M4 with macOS 26.

1. **Get this project.** In Terminal:

   ```bash
   git clone https://github.com/Norther85/Jagged-Alliance-2-recompile-win11-mac.git
   cd Jagged-Alliance-2-recompile-win11-mac
   ```

   If macOS asks to install the command line developer tools first, let it, then run
   these again.
2. **Give it your game.** Make a folder named `cd`, and put GOG's offline installer
   (the Windows one) in the window that opens:

   ```bash
   mkdir cd
   open cd
   ```

3. **Build.** The first time takes 10 to 20 minutes; later runs redo only what has
   changed.

   ```bash
   ./build-mac.sh
   ```

   It needs [Homebrew](https://brew.sh), and offers to install the rest of what is
   missing with it.
4. **Play.** In Finder, double-click **Jagged Alliance 2** in `ja2-recomp/build-mac/`.
   The game is inside the app, so you can move it to Applications. It uses Homebrew's
   SDL2 and ffmpeg: keep those installed.

`./build-mac.sh --help` lists its options. While playing:

| | |
|---|---|
| Cmd+comma | the picture's settings, in a small menu over the game: scaling, vivid color, full screen |
| Ctrl+Cmd+F, or F11 | full screen |
| F12 | the next scaling: fsr (smooth edges, the first choice), sharp, smooth, crt, nearest, integer |
| F9 | vivid color: more color and contrast |
| Ctrl+Cmd | lets go of the mouse; a click in the game takes it back |

The same settings are in the Mac's top bar, under **Picture** (Ctrl+Cmd first, to get
there with the mouse), and are kept for the next start. On a Mac keyboard the F-keys
may need fn held.

Saves and settings are in `~/Library/Application Support/Jagged Alliance 2`, and the
log of the last run (`ja2.log`) too.

## Build and install on Windows

From a PowerShell terminal in this folder (or double-click `build.cmd`):

```powershell
.\build.ps1
```

It goes through these steps:

1. **Checks the requirements** and says how to get anything missing:
   Windows 10/11 64-bit, 4 GB free, Python 3.10+ with `pefile` and `capstone`,
   Visual Studio 2022 or its Build Tools with *Desktop development with C++*
   (CMake and Ninja come with it). `-InstallMissing` installs these with winget
   and pip.
2. **Finds the game**: `-GameDir` if given, else the GOG install (registry),
   else a GOG installer in `cd\`, which it unpacks with innoextract (it never
   runs the installer).
3. **Recompiles**: rebase → catalog → lift → build. A stage whose inputs have
   not changed is skipped, so a rerun after editing the host only rebuilds.
   `-Force` redoes all of them. Each stage's log is in `ja2-recomp\work\logs\`.
4. **Checks** that the new exe maps the game and binds every import.
5. **Installs**: `ja2.exe` in the game folder becomes the recompiled one, the
   original is kept as `ja2.original.exe`, and the game's image goes beside it
   as `ja2.recomp.img`. GOG's `ddraw.dll` (DDrawCompat, only needed by the
   original game) is set aside as `ddraw.gog.dll`. The game starts as before
   (GOG Galaxy, the shortcut, or the exe), and its own options still work
   (`ja2.exe /NOSOUND`).

Options:

| | |
|---|---|
| `-CheckOnly` | check the requirements, nothing else |
| `-InstallMissing` | winget/pip what is missing, then go on |
| `-GameDir DIR` | the folder with `ja2.exe` |
| `-Installer FILE` | a GOG `setup_jagged_alliance_2_*.exe` to unpack |
| `-NoInstall` | build only; run it with `ja2-recomp\build\ja2.exe --run --game DIR` |
| `-Restore` | put the original exe back and remove what the install added |
| `-Force` | redo every stage |
| `-AllowUnknownExe` | build from an exe that is not the known GOG build |
| `-BuildType` | `RelWithDebInfo` (default), `Release`, `Debug` |

A game in `Program Files` needs a terminal opened as administrator for the
install step. If the game is running, quit it first.

## What the host stands in for

JA2 expects a 1999 PC around it. The Windows host (ja2-recomp/src/runtime/host.c)
is where each of those is answered. On a Mac all of Windows is stood in for, by
`pcrecomp/runtime/win32hle`; what is this game's own there is in
`ja2-recomp/mac/port.c`.

- **the CD**: at start the game looks for a CD-ROM drive whose `DATA\` holds
  the five big SLF files (`INTRO`, `LOADSCREENS`, `MAPS`, `NPC_SPEECH`,
  `SPEECH`), the letter from `..\Ja2.ini` `[Ja2 Settings] CD`. The game
  folder's own drive is told it is that CD, and paths on it are read from the
  game folder — the GOG release keeps everything on the hard disk.
- **`..\Ja2.ini` and `..\Ja2.set`**: the game reads and writes them by that
  name relative to a working directory it keeps changing; they map to the game
  folder's own files.
- **the registry**: `HKCU\Software\Wizardry8\Wizardry8key` (the SGP code's
  serial storage, shared with Wizardry 8) is served from `ja2.reg` beside the
  host; nothing is written to the real registry.
- **the picture**: DirectDraw is kept in a window and every frame is shown by
  pcrecomp's presenter (the same as the Commandos ports). GOG's DDrawCompat
  `ddraw.dll` is not used: the system's own DirectDraw is loaded first.

## If something goes wrong

On a Mac, a crash writes `ja2_crash.log` beside the saves.

On Windows, the installed exe writes `ja2_recomp.log` in the game folder. A crash
shows a message and writes `ja2_crash.log` there; it names the lifted function and
the generated C line. `.\build.ps1 -Restore` always gets the original game back.

While playing on Windows: **F10** opens the picture's settings (scaling with AMD FSR first,
vivid color, full screen), F12 goes through the scalings, F9 is vivid color, F11 full
screen. They are kept for the next start.

For development on Windows, run the build in place with its diagnostics:

```powershell
cd ja2-recomp
.\build\ja2.exe --run --game game --watchdog 60 --shot 20 work\menu.bmp
```

`--headless --control FILE` runs the game unseen and takes lines such as `click X Y`,
`key VK` and `shot FILE.bmp` as they are added to FILE; the real mouse is left alone, but
movies stand still there. `--key S VK` and `--click S X Y` send real input at S seconds, `--profile S N`
samples where the game spends its time, `--classic` gives DirectDraw back to
the game, and anything after `--` goes to the game. `--native` runs the
original machine code in the same host (the reference when hunting a lift
bug), `--lift-range LO HI` puts lifted code back for a range.

## Layout

```
build.ps1, build.cmd   the one-step build: requirements, recompile, install, restore
build-mac.sh           the same on a Mac: requirements, recompile, the app
pcrecomp/              the recompiler toolkit and the native32 runtime (from the other projects)
ja2-recomp/            this game's project: lifting scripts, the Windows host, mac/ the Mac one
docs/                  findings and the plan
cd/                    your installer (gitignored)
extract/               the unpacked installer (gitignored)
```

## Tools

| | |
|---|---|
| `ja2-recomp/tools/rebase.py` | copies the exe to `work/rebased/`, checks it is the known GOG build |
| `ja2-recomp/tools/catalog.py` | finds every function (pcrecomp's disasm32 + RTTI) |
| `ja2-recomp/run_lift.py` | lifts the catalogue to C in `src/recomp/gen/` |
| `ja2-recomp/tools/resources.py` | the game's icon, for the recompiled exe |

## Credits and licence

- Recompilation toolkit: **sp00nz**
  ([pcrecomp](https://github.com/sp00nznet/pcrecomp)), MIT. See
  `pcrecomp/NOTICE` and `pcrecomp/LICENSES/`.
- The smooth scaling, on Windows and on the Mac, follows
  [AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR),
  MIT, © Advanced Micro Devices, Inc.
- The host and scripts come from the Commandos and Desperados recompilations,
  under the same MIT licence.
- Jagged Alliance 2 is © Sir-Tech Canada Ltd. (1999), published by Strategy
  First. This repository contains none of its code or data.
