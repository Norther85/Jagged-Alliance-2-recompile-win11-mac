# Jagged Alliance 2 — static recompilation

Jagged Alliance 2 (Sir-Tech Canada, 1999; Strategy First's v1.12, the one GOG
sells) **statically recompiled to C**, so it runs as native code on Windows 11.
One script checks what the build needs, recompiles the game from your copy, and
puts the recompiled exe in place of the original. The Mac port comes later.

It is built the way the Desperados and Commandos recompilations were: the same
toolkit ([sp00nznet/pcrecomp](https://github.com/sp00nznet/pcrecomp), MIT,
kept in `pcrecomp/`), the same one-step build (`build.ps1`), and a small host
that stands in for what the game expects of a 1999 PC: its CD, its ini files
and its registry key.

> **No game files are included, and none are downloaded for you.** You need
> your own copy. The recompiled C is generated on your machine from your copy
> and stays there: it is gitignored, like the game itself.

## Status

| | Status |
|---|---|
| Game exe identified | `ja2.exe`, GOG build 4 (game id 1207658696), v1.12 "Build 04.12.02", linked 2002-12-13, MSVC with a static CRT, DirectDraw |
| Recompiled to C | 15,823 functions, **0 lift errors**, 91.8% of the code range (40 files) |
| Host builds | yes, through `build.ps1` (129 MB, the generated C at /Od) |
| Install / restore | yes: drop-in `ja2.exe`, original kept, `-Restore` puts it back byte-exact |
| Runs | **boots to the main menu**: the Sir-Tech splash, then the game's own menu at 640x480x16, through the lifted code. Not yet checked by hand: sound, the intro movie, clicking, a campaign, save and load |
| Picture | the game draws at 640x480 (16-bit) into its DirectDraw chain, scaled like the other ports: F10 settings, F11 fullscreen, F12 scaling |
| Mac port | later. The runtime has POSIX backends (`ntposix.c`, `w32kposix.c`) |

## Which version of the game

The **GOG release**, installer `setup_jagged_alliance_2_26614298_gog_v4_(80537).exe`
(game id 1207658696). Its exe is `ja2.exe` (2,748,447 bytes, linked 2002-12-13,
32-bit), beside `mss32.dll` (Miles Sound System), `Smackw32.dll` (Smacker
video), GOG's `ddraw.dll` (DDrawCompat) and the `Data\` folder of SLF
archives. Other builds need `-AllowUnknownExe`, and `src/runtime/host.c`
checked: the addresses in it are this exe's.

## Build and install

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

JA2 expects a 1999 PC around it. The host (ja2-recomp/src/runtime/host.c) is
where each of those is answered:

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

The installed exe writes `ja2_recomp.log` in the game folder. A crash shows a
message and writes `ja2_crash.log` there; it names the lifted function and the
generated C line. `.\build.ps1 -Restore` always gets the original game back.

For development, run the build in place with its diagnostics:

```powershell
cd ja2-recomp
.\build\ja2.exe --run --game game --watchdog 60 --shot 20 work\menu.bmp
```

`--key S VK` and `--click S X Y` send input at S seconds, `--profile S N`
samples where the game spends its time, `--classic` gives DirectDraw back to
the game, and anything after `--` goes to the game. `--native` runs the
original machine code in the same host (the reference when hunting a lift
bug), `--lift-range LO HI` puts lifted code back for a range.

## Layout

```
build.ps1, build.cmd   the one-step build: requirements, recompile, install, restore
pcrecomp/              the recompiler toolkit and the native32 runtime (from the other projects)
ja2-recomp/            this game's project: lifting scripts, the Windows host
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
- The host and scripts come from the Commandos and Desperados recompilations,
  under the same MIT licence.
- Jagged Alliance 2 is © Sir-Tech Canada Ltd. (1999), published by Strategy
  First. This repository contains none of its code or data.
