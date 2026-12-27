#!/usr/bin/env python3
"""Return success only when the selected desktop launcher can be opened without rebuilding."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import freshness
import games


def current_launcher(root, game, system):
    """Check the actual executable and both shared and game-specific build inputs."""
    name = game["launcher"]
    if system == "Darwin":
        app = os.path.join(root, name + ".app")
        exe = os.path.join(app, "Contents", "MacOS", name)
    else:
        app = os.path.join(root, name + (".exe" if system == "Windows" else ""))
        exe = app
    if not os.path.isfile(exe) or (system != "Windows" and not os.access(exe, os.X_OK)):
        return False
    stamp = freshness.stamp_of(freshness.launcher_info_path(app, root))
    if not isinstance(stamp, dict) or stamp.get("game") != game["id"]:
        return False
    return (stamp.get("inputs_hash") == freshness.tree_hash(root, freshness.LAUNCHER_INPUTS)
            and stamp.get("launcher_game_hash") == freshness.launcher_game_hash(game["id"], root))


def main():
    if len(sys.argv) != 2:
        return 2
    import platform
    return 0 if current_launcher(games.ROOT, games.load(sys.argv[1]), platform.system()) else 1


if __name__ == "__main__":
    sys.exit(main())
