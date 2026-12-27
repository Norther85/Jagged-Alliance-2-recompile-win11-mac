#!/bin/bash
# build-mac.sh: Jagged Alliance 2 as a Mac app, built on this Mac from your own
# copy of the game. It checks what the Mac needs and says how to get anything
# missing, then recompiles the game's exe to C, builds that and makes the app.
#
#   ./build-mac.sh        the game it finds: GOG's offline installer (the Windows
#                         one, setup_jagged_alliance_2_*.exe) in cd/, or the
#                         game built here before
#   ./build-mac.sh GAME   your game: GOG's installer, or a folder with ja2.exe
#
#   --check            check the Mac and the game; build nothing
#   --install          install what is missing with Homebrew, without asking
#   --relift           recompile the exe to C even if the C is up to date
#   --quick            compile without optimising: quicker to build, slower to run
#   --smoke            then a short test run, with no window
#   -h, --help         this help
#
# Your game, the C made from it and the app stay on this Mac (git ignores them
# all). The app is for you, not for sharing.

set -u
set -o pipefail

ROOT=$(cd "$(dirname "$0")" && pwd) || exit 1
PROJ=$ROOT/ja2-recomp
REL=ja2-recomp
VENV=$ROOT/pcrecomp/.venv
VPY=$VENV/bin/python
MACPORT=$ROOT/pcrecomp/tools/macport/macport.py
NAME='Jagged Alliance 2'
EXENAME=ja2.exe DATNAME=data.slf                   # data.slf is in Data
SETUP='setup_jagged_alliance_2_*.exe'
GOG_SHA=414de4a372ab36e3aa716136a1f40be93a4c126ab9f326cf3d4df33ca0a312fe   # GOG's build 4, v1.12
GAME=$PROJ/game
APP="$PROJ/build-mac/$NAME.app"
DATA="$HOME/Library/Application Support/$NAME"

if [ -t 1 ]; then
  B=$'\033[1m' GRN=$'\033[32m' YEL=$'\033[33m' RED=$'\033[31m' N=$'\033[0m'
else
  B='' GRN='' YEL='' RED='' N=''
fi
step() { printf '\n%s%s%s\n' "$B" "$1" "$N"; }
ok()   { printf '  %sok%s    %s\n' "$GRN" "$N" "$1"; }
no()   { printf '  %sNO%s    %s\n' "$RED" "$N" "$1"; }
note() { printf '  %snote%s  %s\n' "$YEL" "$N" "$1"; }
# What you have to do, line by line; then the script stops.
todo() {
  printf '\n%sTo do:%s\n' "$B" "$N"
  for line in "$@"; do printf '  %s\n' "$line"; done
  printf '\nThen run %s again.\n' "$0"
  exit 1
}
fail() { printf '\n%s%s%s\n' "$RED" "$*" "$N" >&2; exit 1; }
ask() {
  [ -t 0 ] || return 1
  printf '%s [y/N] ' "$1"
  read -r answer || return 1
  case $answer in [yY]*) return 0 ;; esac
  return 1
}
have() { command -v "$1" >/dev/null 2>&1; }
lower() { printf '%s' "$1" | tr '[:upper:]' '[:lower:]'; }
# The file in folder $1 named $2, in any case.
find_in() {
  local f
  for f in "$1"/*; do
    if [ -e "$f" ] && [ "$(lower "$(basename "$f")")" = "$2" ]; then printf '%s\n' "$f"; return 0; fi
  done
  return 1
}
py_ok() { "$1" -c 'import sys; sys.exit(sys.version_info < (3, 10))' 2>/dev/null; }
py_version() { "$1" -c 'import platform; print(platform.python_version())'; }
venv_ok() {
  [ -x "$VPY" ] && "$VPY" -c 'import sys, pefile, capstone
sys.exit(sys.version_info < (3, 10) or capstone.cs_version()[0] != 5)' 2>/dev/null
}

ARGS=("$@")
CHECK=0 INSTALL=0 RELIFT=0 SMOKE=0 QUICK=0 GIVEN=''
while [ $# -gt 0 ]; do
  case $1 in
    --check) CHECK=1 ;;
    --install) INSTALL=1 ;;
    --relift) RELIFT=1 ;;
    --quick) QUICK=1 ;;
    --smoke) SMOKE=1 ;;
    -h|--help) sed -n '2,/^$/{s/^# \{0,1\}//;p;}' "$0"; exit 0 ;;
    -*) fail "$1: no such option (--help lists them)" ;;
    *) [ -z "$GIVEN" ] || fail "one game only (--help says what to give)"; GIVEN=$1 ;;
  esac
  shift
done

# What was given: GOG's installer, or the game's folder (or its exe).
KIND=''
ASKED=$GIVEN
if [ -n "$GIVEN" ]; then
  [ -e "$GIVEN" ] || fail "$GIVEN: no such file or folder"
  GIVEN=$(cd "$(dirname "$GIVEN")" && pwd)/$(basename "$GIVEN")
  if [ -d "$GIVEN" ]; then
    KIND=folder
  else
    case $(lower "$(basename "$GIVEN")") in
      ja2.exe) GIVEN=$(dirname "$GIVEN") KIND=folder ;;
      setup_*jagged_alliance*.exe) KIND=installer ;;
      *) fail "$GIVEN: give GOG's installer (setup_jagged_alliance_2_*.exe) or the folder with ja2.exe" ;;
    esac
  fi
elif [ ! -e "$GAME" ]; then                     # not unpacked yet: the installer in cd/
  for f in "$ROOT/cd/"$SETUP; do
    if [ -e "$f" ]; then GIVEN=$f KIND=installer; break; fi
  done
fi
step "$NAME"

# ---------------------------------------------------------------- the Mac
step "This Mac"
[ "$(uname -s)" = Darwin ] || fail "This script is for macOS. On Windows, README.md has the steps."
if [ "$(sysctl -n sysctl.proc_translated 2>/dev/null)" = 1 ]; then
  no "this Terminal runs under Rosetta, as an Intel program"
  todo "Quit Terminal. In Finder, Applications, Utilities, choose Terminal, Get Info," \
       "and untick \"Open using Rosetta\"."
fi
if [ "$(uname -m)" = arm64 ]; then
  ok "macOS $(sw_vers -productVersion) on Apple silicon"
else
  note "macOS $(sw_vers -productVersion) on an Intel Mac: it should build, but it was tested only on Apple silicon"
fi
FREE=$(df -Pk "$ROOT" | awk 'NR == 2 {print int($4 / 1048576)}')
if [ "$FREE" -lt 3 ]; then
  no "free space: $FREE GB, where about 3 GB is needed (the game, the app, the C, the build)"
  todo "Make room on this disk, or move this folder to a disk with more"
fi
ok "free space: $FREE GB (about 3 GB is needed)"
# Compiling takes gigabytes of memory, and macOS lends itself more from its own
# disk: with that nearly full, fewer files at a time, or it fills up.
SYSFREE=$(df -Pk "$HOME" | awk 'NR == 2 {print int($4 / 1048576)}')
if [ "$SYSFREE" -lt 4 ]; then
  export CMAKE_BUILD_PARALLEL_LEVEL=2
  note "this Mac's own disk has only $SYSFREE GB free: building two files at a time, which takes longer"
fi

if xcode-select -p >/dev/null 2>&1 && xcrun --find clang >/dev/null 2>&1; then
  ok "Xcode command line tools: $(xcrun clang --version 2>/dev/null | head -1)"
else
  no "Xcode command line tools: the C compiler"
  todo "xcode-select --install" "(a window asks to install them; it takes a few minutes)"
fi

BREW=$(command -v brew 2>/dev/null)
ON_PATH=$BREW
if [ -z "$BREW" ]; then
  for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do
    if [ -x "$b" ]; then BREW=$b; break; fi
  done
fi
if [ -z "$BREW" ]; then
  no "Homebrew: it installs the tools and libraries the build uses"
  todo "Install Homebrew, as https://brew.sh shows:" \
       '  /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"' \
       'and run the "Next steps" commands it prints at its end.'
fi
BREW_PREFIX=$("$BREW" --prefix)
if [ "$(uname -m)" = arm64 ] && [ "$BREW_PREFIX" != /opt/homebrew ]; then
  no "Homebrew in $BREW_PREFIX: that is the Intel one, and this Mac needs the Apple silicon one"
  todo "Install Homebrew again (https://brew.sh) in a Terminal that is not under Rosetta: it goes to /opt/homebrew"
fi
PATH=$BREW_PREFIX/bin:$BREW_PREFIX/sbin:$PATH
ok "Homebrew, in $BREW_PREFIX"
[ -n "$ON_PATH" ] || note "brew is not on your PATH: run the \"Next steps\" Homebrew printed when it installed"

# ---------------------------------------------------------------- tools and libraries
step "Tools and libraries"
MISSING=''
need_cmd() {   # the command, its Homebrew formula, what it is for
  if have "$1"; then ok "$1: $3"; else no "$1: $3"; MISSING="$MISSING $2"; fi
}
need_lib() {   # the pkg-config module, its Homebrew formula, what it is for
  if have pkg-config && pkg-config --exists "$1"; then
    ok "$1 $(pkg-config --modversion "$1"): $3"
  else
    no "$1: $3"; MISSING="$MISSING $2"
  fi
}
need_cmd cmake cmake "runs the build"
need_cmd ninja ninja "runs the build"
need_cmd pkg-config pkgconf "finds the libraries"
need_lib sdl2 sdl2 "the window, the sound, the mouse and the keys"
need_lib SDL2_ttf sdl2_ttf "text drawn with fonts"
need_lib libavformat ffmpeg "the movies and the voices"
if [ "$KIND" = installer ]; then need_cmd innoextract innoextract "unpacks GOG's installer"; fi

PY=''
if venv_ok; then
  ok "Python $(py_version "$VPY"), with pefile and capstone (pcrecomp/.venv): runs the recompiler"
elif [ -x "$VPY" ] && py_ok "$VPY"; then
  ok "Python $(py_version "$VPY") (pcrecomp/.venv): pefile and capstone go into it when building"
else
  for p in python3.13 python3.12 python3.14 python3.11 python3.10 python3; do
    c=$(command -v "$p" 2>/dev/null) || continue
    if py_ok "$c"; then PY=$c; break; fi
  done
  if [ -n "$PY" ]; then
    ok "Python $(py_version "$PY"): runs the recompiler (pcrecomp/.venv is made from it when building)"
  else
    no "Python 3.10 or newer: runs the recompiler"; MISSING="$MISSING python"
  fi
fi

if [ -n "$MISSING" ]; then
  echo
  if [ "$INSTALL" = 1 ] || { [ "$CHECK" = 0 ] && ask "Install them now with Homebrew (brew install$MISSING)?"; }; then
    # shellcheck disable=SC2086  # MISSING is a list of formulas
    "$BREW" install $MISSING || fail "brew install failed: see above"
    exec /bin/bash "$0" ${ARGS[@]+"${ARGS[@]}"}
  fi
  todo "brew install$MISSING"
fi

# ---------------------------------------------------------------- the game
step "Your game"
mkdir -p "$PROJ/work" || fail "cannot write in $PROJ"
MARK=$PROJ/work/game-unpacked-from        # which installer $REL/game came from
GAMEDIR=$GAME
if [ "$KIND" = installer ]; then
  ok "GOG's installer: $(basename "$GIVEN")"
  if [ -e "$GAME" ] && [ ! -L "$GAME" ]; then
    if [ "$(cat "$MARK" 2>/dev/null)" = "$(basename "$GIVEN")" ]; then
      ok "unpacked before, into $REL/game"
      KIND=unpacked
    else
      no "$REL/game is there already: a game unpacked or copied there before"
      todo "Delete that folder to unpack this installer there," \
           "or run $0 with no GAME to build the game that is there"
    fi
  elif [ "$CHECK" = 1 ]; then
    note "it is unpacked into $REL/game when building, and $EXENAME checked then"
  else
    new=$PROJ/work/unpack
    if [ -e "$new" ]; then
      no "$REL/work/unpack is there: an unpacking that did not finish"
      todo "Delete that folder"
    fi
    mkdir -p "$new" || fail "cannot make $new"
    echo "  unpacking"
    if ! innoextract --gog --language en-US --silent -d "$new" "$GIVEN" > "$PROJ/work/unpack.log" 2>&1; then
      tail -5 "$PROJ/work/unpack.log"
      fail "innoextract could not unpack $(basename "$GIVEN") (its whole output: $PROJ/work/unpack.log)"
    fi
    exe=$(find "$new" -maxdepth 3 -type f -iname "$EXENAME" | head -1)
    [ -n "$exe" ] || fail "the installer had no $EXENAME: is it GOG's $NAME?"
    from=$(dirname "$exe")
    # GOG's installer puts these beside the game itself at its end (the settings
    # and an empty Data/Temp); innoextract leaves them in __support.
    if [ -d "$from/__support/app" ]; then cp -R "$from/__support/app/" "$from/" || fail "cannot copy the game's settings"; fi
    rm -f "$GAME"                                  # a link to a folder given before
    mv "$from" "$GAME" || fail "cannot move the game to $GAME"
    rmdir "$new" 2>/dev/null                       # empty, if the game was in a folder of its own
    printf '%s\n' "$(basename "$GIVEN")" > "$MARK"
    ok "unpacked into $REL/game"
    KIND=unpacked
  fi
elif [ "$KIND" = folder ]; then
  GAMEDIR=$GIVEN
  if ! find_in "$GAMEDIR" "$EXENAME" >/dev/null && [ -d "$GAMEDIR/app" ]; then GAMEDIR=$GAMEDIR/app; fi
  if [ -e "$GAME" ] && [ ! -L "$GAME" ]; then
    if [ "$(cd "$GAME" && pwd -P)" != "$(cd "$GAMEDIR" && pwd -P)" ]; then
      no "$REL/game is a folder already, not a link to one"
      todo "Remove it or move it away to build $GIVEN," \
           "or run $0 with no GAME to build the game that is there"
    fi
  elif [ "$CHECK" = 0 ]; then
    rm -f "$GAME" && ln -s "$GAMEDIR" "$GAME" || fail "cannot link $GAME to $GAMEDIR"
  fi
  ok "$GAMEDIR ($REL/game links to it)"
elif [ -L "$GAME" ] && [ ! -e "$GAME" ]; then
  no "$REL/game links to $(readlink "$GAME"), which is not there any more"
  todo "Run $0 with your game's folder or GOG's installer"
elif [ ! -e "$GAME" ]; then
  no "no game given yet"
  todo "Put GOG's offline installer (the Windows one, setup_jagged_alliance_2_*.exe) in cd/," \
       "or give this script your copy of the game, one of:" \
       "  $0 \"\$HOME/Downloads/setup_jagged_alliance_2_....exe\"" \
       "  $0 /path/to/the/game" \
       "      the folder with $EXENAME, from a PC the game is installed on"
else
  ok "$REL/game$( [ -L "$GAME" ] && printf ' (a link to %s)' "$(readlink "$GAME")")"
fi

SHA=''
if [ "$KIND" != installer ]; then
  EXE=$(find_in "$GAMEDIR" "$EXENAME") || {
    no "no $EXENAME in $GAMEDIR"
    todo "Give the folder the game is installed in: the one with $EXENAME and the Data folder"
  }
  { D=$(find_in "$GAMEDIR" data) && find_in "$D" "$DATNAME" >/dev/null; } || {
    no "no Data folder with Data.slf beside $EXENAME: that is the game's data"
    todo "Give the whole game folder: $EXENAME and the Data folder"
  }
  if find_in "$GAMEDIR" ja2.original.exe >/dev/null; then
    no "ja2.exe in $GAMEDIR is the recompiled one: build.ps1 installed it there"
    todo "On that PC, run .\\build.ps1 -Restore, or give this script GOG's installer instead"
  fi
  SHA=$(shasum -a 256 "$EXE" | awk '{print $1}')
  if [ "$SHA" = "$GOG_SHA" ]; then
    ok "$(basename "$EXE"): GOG's release, version 1.12 (the tested one)"
  else
    note "$(basename "$EXE") is not a version this was tested with (sha256 ${SHA:0:16}...):"
    note "it is built anyway, but may crash where it differs. GOG's release is the tested one."
  fi
fi

if [ "$CHECK" = 1 ]; then
  step "Ready"
  echo "  To build the app: $0${ASKED:+ \"$ASKED\"}"
  exit 0
fi

# ---------------------------------------------------------------- Python packages
if ! venv_ok; then
  step "Python packages, in pcrecomp/.venv"
  if [ -e "$VENV" ] && ! py_ok "$VPY"; then
    no "pcrecomp/.venv is there, but not with Python 3.10 or newer"
    todo "rm -rf pcrecomp/.venv"
  fi
  if [ ! -x "$VPY" ]; then "$PY" -m venv "$VENV" || fail "could not make pcrecomp/.venv with $PY"; fi
  "$VPY" -m pip install --disable-pip-version-check --quiet -r "$ROOT/pcrecomp/requirements.txt" ||
    fail "pip could not install pefile and capstone: see above"
  venv_ok || fail "pcrecomp/.venv still has no pefile, or no capstone 5"
  ok "pefile and capstone, in pcrecomp/.venv"
fi

# ---------------------------------------------------------------- the C
# What the C is made with, besides the exe: these tools and the toolkit's. The
# record is this script's own (lift-mac.stamp): build.ps1 keeps its stamps, and a
# Mac and a PC can work in one shared folder.
lifter_sum() {
  {
    cat "$PROJ/run_lift.py" "$PROJ"/tools/{rebase,catalog}.py
    find "$PROJ/tools/seeds" -type f 2>/dev/null | LC_ALL=C sort | while IFS= read -r f; do cat "$f"; done
    find "$ROOT/pcrecomp/tools" -name '*.py' ! -path '*/macport/*' ! -path '*/__pycache__/*' |
      LC_ALL=C sort | while IFS= read -r f; do cat "$f"; done
  } | shasum -a 256 | awk '{print $1}'
}
step "Recompiling $EXENAME to C"
STAMP=$PROJ/work/lift-mac.stamp
want="$SHA $(lifter_sum)"
if [ "$RELIFT" = 0 ] && [ -d "$PROJ/src/recomp/gen/ja2" ] && [ "$(cat "$STAMP" 2>/dev/null)" = "$want" ]; then
  ok "the C is up to date with this $EXENAME (--relift makes it again)"
else
  echo "  a few minutes"
  t0=$SECONDS
  rm -f "$STAMP"
  (cd "$PROJ" && "$VPY" -I tools/rebase.py && "$VPY" -I tools/catalog.py --force && "$VPY" -I run_lift.py) ||
    fail "recompiling failed: see above"
  printf '%s\n' "$want" > "$STAMP"
  ok "the C, in $REL/src/recomp/gen ($((SECONDS - t0)) s)"
fi

# ---------------------------------------------------------------- the build and the app
if [ "$QUICK" = 1 ]; then OPT=OFF T='about a minute'; else OPT=ON T='five to fifteen minutes'; fi
step "Building ($T the first time)"
if [ -f "$PROJ/build-mac/CMakeCache.txt" ]; then       # built before, perhaps the other way
  grep -q "^PCRECOMP_GEN_OPT:BOOL=$OPT\$" "$PROJ/build-mac/CMakeCache.txt" ||
    cmake -DPCRECOMP_GEN_OPT=$OPT "$PROJ/build-mac" >/dev/null || fail "cmake failed in $PROJ/build-mac"
else
  cmake -S "$PROJ" -B "$PROJ/build-mac" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DPCRECOMP_GEN_OPT=$OPT >/dev/null ||
    fail "cmake failed: see above"
fi
"$VPY" -I "$MACPORT" build "$PROJ" || fail "the build failed: see above"

# The app holds a copy of the game, and copying and signing it takes minutes on a
# network folder: it is made again only for another program, exe or game folder.
# The program counts by its content: on a network folder its date can still move by
# a second or two after the linker is done, and an unchanged app was made again.
step "Making the app"
MADE=$PROJ/build-mac/app.stamp
want="$(cat "$STAMP") $(shasum -a 256 < "$PROJ/build-mac/ja2") $(shasum -a 256 "$MACPORT" | awk '{print $1}') $(readlink "$GAME") $(cat "$MARK" 2>/dev/null)"
if [ "$RELIFT" = 0 ] && [ -x "$APP/Contents/MacOS/ja2" ] && [ "$(cat "$MADE" 2>/dev/null)" = "$want" ]; then
  ok "the app is up to date (delete it to have it made again)"
else
  rm -f "$MADE"
  "$VPY" -I "$MACPORT" app "$PROJ" || fail "making the app failed: see above"
  printf '%s\n' "$want" > "$MADE"
fi

if [ "$SMOKE" = 1 ]; then
  step "A short test run, no window"
  "$VPY" -I "$MACPORT" smoke "$PROJ" || fail "the test run failed: see above"
fi

step "Done"
cat <<EOF
  The app:  $REL/build-mac/$NAME.app
  Play:     open "$APP"
            or drag it to Applications first: the game is inside it.
            It uses Homebrew's SDL2 and ffmpeg, so keep those installed.
  Keys:     Cmd+comma opens the picture's settings (they are in the top bar too),
            Ctrl+Cmd+F full screen, Ctrl+Cmd lets go of the mouse
  Saves:    $DATA
EOF
