#!/usr/bin/env python3
"""Headless verification of VU1 fallback and prelit strips with a synthetic upload. No game or GPU."""
import headless

if __name__ == "__main__":
    runtime = "third_party/PS2Recomp/ps2xRuntime/"
    headless.run_check(__doc__, "port_geometry", ["tests/port_geometry/check.cpp"],
                       includes=[runtime + "include", runtime + "host_include"],
                       deps=["src/core/vu1/*.h", runtime + "include/runtime/ps2_vu1*.h",
                             runtime + "include/runtime/ps2_hle_survey.h", runtime + "include/runtime/gs/gs*.h",
                             runtime + "host_include/runtime/ps2_vu1_fast.h"],
                       flags=("-std=c++20", "-O1", "-Wall", "-DPS2X_VU1V_SCALAR"), label="port geometry")
