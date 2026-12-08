#!/usr/bin/env python3
"""The PC ped posing check (tests/ped_pose/ped_pose_check.cpp): builds src/game/sa_pedpose.cpp and sa_rwpc.cpp with this
computer's C++ compiler - no game, no mod files - and runs it.

    python3 tools/ped_pose_check.py                              synthetic skeletons: a PC ped with other bone offsets, rest
                                                                 pose, root and an extra bone, posed from a console palette
    python3 tools/ped_pose_check.py --dff PC.dff CONSOLE.dff     a report on two real skeletons, side by side (bone offsets
                                                                 and rest rotations per HAnim node id); your files, read only

Exits non-zero on a failure.
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

SOURCES = ["tests/ped_pose/ped_pose_check.cpp", "src/game/sa_pedpose.cpp", "src/game/sa_rwpc.cpp"]


def main():
    exe = headless.build_test("ped_pose_check", SOURCES, deps=["src/game/sa_pedpose.h", "src/game/sa_rwpc.h"], label="ped-pose-check")
    sys.exit(subprocess.call([exe, *sys.argv[1:]]))


if __name__ == "__main__":
    main()
