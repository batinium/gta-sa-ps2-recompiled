#!/bin/sh
# RecompLauncher's entry (recomplauncher.json): "prepare" builds the game from your disc, "play" starts it.
# Without an argument it is ./start.sh. Never asks anything.
cd "$(dirname "$0")" || exit 1
if [ $# -eq 0 ]; then
    # Easy Setup turned off: our own launcher, its data still in RecompLauncher's folder (which folders: tools/recomplauncher.py env)
    if [ -n "$RECOMPLAUNCHER_DATA" ] && command -v python3 >/dev/null 2>&1; then
        eval "$(python3 -I tools/recomplauncher.py env --shell)"
    fi
    exec ./start.sh
fi
if [ "$(uname)" = "Darwin" ] && ! xcode-select -p >/dev/null 2>&1; then
    echo "Apple's Command Line Tools are missing: run xcode-select --install in Terminal, then press Set Up again."
    exit 1
fi
if ! python3 -c 'import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)' 2>/dev/null; then
    echo "Python 3.8 or newer is needed: install python3 with your package manager, then press Set Up again."
    exit 1
fi
exec python3 -I tools/recomplauncher.py "$@"
