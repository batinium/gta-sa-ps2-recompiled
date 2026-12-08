#!/bin/sh
# macOS: double-click this file. It runs ./start.sh from this folder, which builds the launcher and opens it.
cd "$(dirname "$0")" || exit 1
exec ./start.sh "$@"
