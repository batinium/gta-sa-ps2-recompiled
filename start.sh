#!/bin/sh
# Builds the launcher from this clone (seconds when nothing changed) and starts it (macOS, Linux).
#   ./start.sh               build the launcher, start it
#   ./start.sh pull          git pull first (fast-forward only; a git clone only), then build and start
#   ./start.sh --no-launch   build, but do not open the launcher (scripts, hidden runs)
#   ./start.sh --help        this text
# The launcher then builds the game from your own disc; nothing from the game is in this folder.
set -e
PULL=0
LAUNCH=1
for arg in "$@"; do
    case "$arg" in
        -h|--help)
            cat <<'USAGE'
Usage: ./start.sh [pull] [--no-launch]

Checks this computer, builds the launcher from this clone and starts it.
  pull         git pull first (fast-forward only; a git clone only)
  --no-launch  build, but do not open the launcher
  -h, --help   show this text
USAGE
            exit 0 ;;
        pull) PULL=1 ;;
        --no-launch) LAUNCH=0 ;;
        *) echo "Unknown option: $arg (see ./start.sh --help)"; exit 2 ;;
    esac
done
cd "$(dirname "$0")"
# a person starting the game never waits in the dev build queue (tools/slots.py); agents call tools/build.py directly
export SA_NO_SLOT=1
# macOS: Apple's Command Line Tools bring the compiler, git and Python 3: open Apple's installer when they are missing
# (a bare Mac only has a python3 stub that opens a popup, so this comes first)
if [ "$(uname)" = "Darwin" ] && ! xcode-select -p >/dev/null 2>&1; then
    echo "Apple's Command Line Tools (compiler, git, Python) are needed: opening Apple's installer. Run this again when it finishes."
    xcode-select --install || true
    exit 1
fi
python3 -c 'import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)' || { echo "Python 3.8 or newer is needed: install python3 with your package manager (for example: sudo apt install python3 git)"; exit 1; }
# git is only needed for the first build (it downloads the libraries into deps/); an update from the launcher (Settings > Updates)
# replaces the source from a tarball and needs no git
[ -d deps ] || command -v git >/dev/null || echo "[!] git not found: the first build downloads the libraries with it (for example: sudo apt install git)"
if [ "$PULL" = 1 ]; then
    [ -d .git ] || { echo "This folder is not a git clone, so there is nothing to pull: update it from the launcher (Settings > Updates)."; exit 1; }
    git pull --ff-only
fi
echo "--- checking this computer (nothing is changed) ---"
python3 tools/doctor.py || true
echo "--- building the launcher ---"
python3 tools/build.py --launcher
[ "$LAUNCH" = 1 ] || { echo "Built. Not starting the launcher (--no-launch)."; exit 0; }
if [ "$(uname)" = "Darwin" ]; then open GTASALauncher.app; else ./GTASALauncher & fi
