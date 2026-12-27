#!/bin/sh
# Builds the launcher from this clone (seconds when nothing changed) and starts it (macOS, Linux).
#   ./start.sh               build the launcher, start it
#   ./start.sh pull          git pull first (fast-forward only; a git clone only), then build and start
#   ./start.sh update        GTA Stories' ...-source.zip folder only: update it to the newest release first
#   ./start.sh --no-launch   build, but do not open the launcher (scripts, hidden runs)
#   ./start.sh --help        this text
# The same script serves every game; tools/games.py says which one this folder is for (--game NAME when there are several).
# The launcher then builds the game from your own disc; nothing from the game is in this folder.
set -e
PULL=0
UPDATE=0
NEXT=
LAUNCH=1
for arg in "$@"; do
    if [ "$NEXT" = game ]; then export RECOMP_GAME="$arg"; NEXT=; continue; fi
    case "$arg" in
        -h|--help)
            cat <<'USAGE'
Usage: ./start.sh [pull | update] [--no-launch]

Checks this computer, builds the launcher from this clone and starts it.
  pull         git pull first (fast-forward only; a git clone only)
  update       GTA Stories' ...-source.zip folder only: update it to the newest release first (the download's
               checksum is checked). Everything else updates from the launcher (Settings > Updates)
  --no-launch  build, but do not open the launcher
  -h, --help   show this text
USAGE
            exit 0 ;;
        pull) PULL=1 ;;
        update) UPDATE=1 ;;
        --updated) ;;  # this script started again by "update" (the new copy of itself)
        --game) NEXT=game ;;
        --game=*) export RECOMP_GAME="${arg#--game=}" ;;
        --no-launch) LAUNCH=0 ;;
        *) echo "Unknown option: $arg (see ./start.sh --help)"; exit 2 ;;
    esac
done
cd "$(dirname "$0")"
# with sudo every file made here would be root's, and the next normal start could not write them. A real login as root goes on
if [ "$(id -u)" = 0 ] && [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != root ]; then
    echo "Please start this again without sudo: it needs no administrator, and with sudo its files would no longer belong to you."
    if [ -n "$(find . -maxdepth 4 -user 0 2>/dev/null | head -n 1)" ]; then
        echo "Some files here belong to the administrator (root) already. This gives them back to you:"
        printf "    sudo chown -R %s '%s'\n" "$SUDO_USER" "$(pwd | sed "s/'/'\\\\''/g")"
    fi
    exit 1
fi
# a person starting the game never waits in the dev build queue (tools/slots.py); agents call tools/build.py directly
export SA_NO_SLOT=1
# macOS: Apple's Command Line Tools bring the compiler, git and Python 3: open Apple's installer when they are missing
# (a bare Mac only has a python3 stub that opens a popup, so this comes first)
if [ "$(uname)" = "Darwin" ] && ! xcode-select -p >/dev/null 2>&1; then
    echo "Apple's Command Line Tools (compiler, git, Python) are needed: opening Apple's installer. Run this again when it finishes."
    xcode-select --install || true
    exit 1
fi
python3 -c 'import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)' || {
    echo "Python 3.8 or newer is needed. Install it with your package manager, then run this again. Nothing is installed for you; the command is one of:"
    echo "    sudo apt install python3           (Debian, Ubuntu)"
    echo "    sudo dnf install python3           (Fedora)"
    echo "    sudo pacman -S --needed python     (Arch)"
    exit 1
}
game=$(python3 tools/games.py --shell) || exit 1
eval "$game"
# opened by hand in a folder RecompLauncher set up: the same data folder and build (tools/recomplauncher.py)
if [ -f recomplauncher-data.txt ] && [ -f tools/recomplauncher.py ]; then
    eval "$(python3 -I tools/recomplauncher.py env --shell)"
fi
# Open a current launcher immediately. Pull, update and build-only requests still run their full workflows.
if [ "$PULL" = 0 ] && [ "$UPDATE" = 0 ] && [ "$LAUNCH" = 1 ] &&
   python3 -I tools/start_launcher.py "$GAME_ID"; then
    if [ "$(uname)" = "Darwin" ]; then open "$GAME_LAUNCHER.app"; else "./$GAME_LAUNCHER" & fi
    exit 0
fi
# Check platform prerequisites only when a launcher build is needed.
python3 tools/setup_report.py --check-platform || exit 1
if [ "$UPDATE" = 1 ]; then
    if [ -e .git ]; then echo "This folder is a git clone: update it with ./start.sh pull"; exit 1; fi
    [ -n "$GAME_UPDATE" ] || { echo "Update it from the launcher: Settings > Updates."; exit 1; }
    python3 "$GAME_UPDATE" apply || { echo "The update did not finish: nothing was changed (see above)."; exit 1; }
    # the updated files may include this script: the new copy builds and launches
    if [ "$LAUNCH" = 1 ]; then exec sh ./start.sh --updated; else exec sh ./start.sh --updated --no-launch; fi
fi
if [ "$PULL" = 1 ]; then
    [ -d .git ] || { echo "This folder is not a git clone, so there is nothing to pull: update it from the launcher (Settings > Updates)."; exit 1; }
    git pull --ff-only
fi
echo "--- checking this computer (nothing is changed) ---"
python3 "$GAME_DOCTOR" || true
# a first start downloads and builds: say so before it looks stuck
python3 tools/setup_report.py --first-start || true
echo "--- building the launcher ---"
# shellcheck disable=SC2086 # GAME_ARGS is a list of words
python3 "$GAME_SCRIPT" $GAME_ARGS || { code=$?; python3 tools/setup_report.py --step "building the launcher" --code "$code" || true; exit "$code"; }
[ "$LAUNCH" = 1 ] || { echo "Built. Not starting the launcher (--no-launch)."; exit 0; }
if [ "$(uname)" = "Darwin" ]; then open "$GAME_LAUNCHER.app"; else "./$GAME_LAUNCHER" & fi
