#!/usr/bin/env python3
"""Check the iOS pack loader with synthetic code in a headless macOS bundle.

This exercises macOS CFBundle and dlopen, not iOS device signing or game boot.
No game files, device, GUI, or signing identity are needed.
"""
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

import headless


def main():
    if sys.platform != "darwin":
        print("ios-pack-load-check: requires macOS CoreFoundation")
        return 77
    compiler = headless.compiler()
    if not compiler:
        print("ios-pack-load-check: no C++ compiler")
        return 77
    scratch = Path(headless.ROOT) / "build" / "scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ios-pack-load-check-", dir=scratch) as temp:
        contents = Path(temp) / "Probe.app" / "Contents"
        macos = contents / "MacOS"
        framework = contents / "Frameworks" / "RecompGame_probe.framework"
        framework.mkdir(parents=True)
        with (contents / "Info.plist").open("wb") as f:
            plistlib.dump({"CFBundleExecutable": "Probe", "CFBundleIdentifier": "org.recomp.loader-probe",
                           "CFBundlePackageType": "APPL", "CFBundleVersion": "1"}, f)
        with (framework / "Info.plist").open("wb") as f:
            plistlib.dump({"CFBundleExecutable": "RecompGame_probe", "CFBundleIdentifier": "org.recomp.game-probe",
                           "CFBundleName": "RecompGame_probe", "CFBundlePackageType": "FMWK", "CFBundleVersion": "1"}, f)
        # The host compiles the production loader against the small synthetic runtime header.
        host = headless.build_test(
            "ios-pack-load-check", ["tests/ios_pack_load/check.cpp", "src/ios/game_pack.cpp"], "Probe", out_dir=str(macos),
            includes=["tests/ios_pack_load"], libs=["-framework", "CoreFoundation"], incremental=False,
            flags=headless.FLAGS + ('-DRECOMP_PACK_ABI=1', '-DRECOMP_PACK_HEADERS="abc123"', '-DRECOMP_PACK_LAYOUT=""'))
        subprocess.run([compiler, *headless.FLAGS, "-dynamiclib", "-Wl,-install_name,@rpath/RecompGame_probe.framework/RecompGame_probe",
                        os.path.join(headless.ROOT, "tests/ios_pack_load/framework.cpp"), "-o", str(framework / "RecompGame_probe")],
                       check=True)
        return subprocess.run([host], timeout=30).returncode


if __name__ == "__main__":
    sys.exit(main())
