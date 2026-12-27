# Jagged Alliance 2: static recompilation

Goal: run Jagged Alliance 2 (v1.12, the GOG release) as native code recompiled from the
user's own copy, on Windows 11 and macOS.

**Read `docs/plan.md` first**: findings, current state and next step live there.

## This game

- `ja2-recomp/` is the project. `tools/` and `run_lift.py` make the C;
  `src/runtime/host.c` is the Windows host, `mac/port.c` the Mac one. `game`, `work`,
  `src/recomp/gen`, `build` and `build-mac` are generated.
- The exe is `ja2.exe`, "Build 04.12.02": its sha256 is in `tools/rebase.py`. It is
  loaded at 0x00400000, and the addresses in `host.c` are this exe's.
- It looks for its CD: a CD-ROM drive whose `DATA\` holds five big SLF files. The GOG
  copy has them in the game's folder, so the host says that this folder's drive is the CD.
- It names `..\Ja2.ini` and `..\Ja2.set` from a working directory it keeps changing. The
  host gives it the ones in the game's folder.
- Registry: `HKCU\Software\Wizardry8\Wizardry8key`, made by the game itself. The Windows
  host serves it from `ja2.reg` beside the program, never the real registry.
- Saves are in `SavedGames` in the game's folder. Tests must not write to the user's own:
  give them a copy of the game (`--game DIR`), or on a Mac `--data DIR`.
- It reads the mouse and the keyboard through its own hooks (`WH_MOUSE`, `WH_KEYBOARD`),
  so posted messages never reach it. On Windows a test runs unseen with
  `--headless --control FILE`, which gives input straight to those hooks; movies stand
  still there, so look at those in a window. On a Mac it has to send real input.

## Pipeline

`.\build.ps1` does everything from the installer in `cd\` and skips what is up to date; on a
Mac, `./build-mac.sh`. One step by hand, from `ja2-recomp\`:

```powershell
py -3 tools\rebase.py; py -3 tools\catalog.py; py -3 run_lift.py; .\build.cmd
```

`build\ja2.exe --dry-run` must end with `imports: 0 unresolved`. A run with a picture:
`build\ja2.exe --run --game game --watchdog 60 --shot 20 work\menu.bmp`. On a Mac, a test
with no window: `python3 -I ../pcrecomp/tools/macport/macport.py smoke .`

# Rules for every recompilation project

This part is not about this game. Copy it to the next project as it is.

## Game files

- Never commit or publish game files or anything generated from them: exe, dll,
  data, videos, installers, rebased images, catalogs, lifted C, saves. No links
  to where to get them either.
- Keep the installer in `cd\` untouched. Unpack it with innoextract into
  `extract\`; do not run it.
- Before a push, read `git ls-files` and check that nothing above is in it.

## Working

- Commit, push, open issues or reply to people only when the user asks.
- Say when a test window will open and for how long.
- Measure before guessing: logs, `--profile`, screenshots, a tracing build.
- Mark something as working only with evidence, and say who checked it: a
  script, or the user playing by hand.
- Write findings in `docs/plan.md` as you go, with addresses, including what
  failed and why.
- Explain in code comments why a host shim or patch exists.
- `pcrecomp/` is a copy of the shared toolkit. Start a new project from the
  newest copy (compare them, do not assume). List every local fix in
  `docs/plan.md`, so it can go to the other projects and upstream
  (https://github.com/sp00nznet/pcrecomp).

## Steps for a new game

1. Check what already exists: source ports, ScummVM, other recompilations.
2. Unpack, hash and analyse the exe and its DLLs: 32-bit PE, packed or not,
   linker, bases, relocations, imports, copy protection.
3. Rebase, catalog, lift. Aim for 0 lift errors, then compare the function
   catalog with Ghidra's (REA): lift errors do not show functions never found.
4. Host: bind every import, dry run, then first boot.
5. Menu, gameplay, sound, video, saves; then windowed mode and scaling.
6. `build.ps1` with check, build, install and restore.
7. Mac port.

## Public repository

People read these repositories and https://recomp.fyi lists them, so what they
say has to be true today.

- `README.md` says what works, what does not, which release is needed, how to
  build, and that no game files are included. Credit pcrecomp.
- `.recomp.json` in the root describes the project
  (spec: https://recomp.fyi/spec). Update it in the same commit that changes the
  status, and keep it in step with the README.
- `status`: `exploring` (feasibility), `in-progress` (actively worked on),
  `playable` (start to finish, rough edges), `released` (public build),
  `complete`, `paused`. The user decides it; propose a change, do not make it
  alone. Reaching the menu or one mission is not `playable`.
- Leave out any field that is not known. Never invent one.
