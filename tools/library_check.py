#!/usr/bin/env python3
"""Check launcher library metadata and planning with synthetic responses, entirely offline."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless


def main():
    root = Path(headless.ROOT)
    with tempfile.TemporaryDirectory(prefix="library-check-") as tmp:
        folder = Path(tmp)
        # Prefer CMake's generated index. A standalone fixture can run before a launcher build.
        generated = root / "build/launcher/library_data.h"
        if generated.is_file():
            (folder / "library_data.h").write_bytes(generated.read_bytes())
        else:
            catalog = json.loads((root / "launcher/core/library_catalog.json").read_text(encoding="utf-8"))
            rows = []
            for title in catalog["titles"]:
                project = catalog["projects"][title["project"]]
                fields = [title["id"], title["name"], title["group"], project["repository"],
                          project["launcher"], project["version_file"], project["android_id"]]
                values = [json.dumps(v, ensure_ascii=False) for v in fields]
                values += [str(title["color"]) + "u", str(title["art"]), json.dumps(project["assets"], ensure_ascii=False), json.dumps(project["published"]), json.dumps(title["project"])]
                rows.append("{" + ", ".join(values) + "},\n")
            (folder / "library_data.h").write_text("".join(rows), encoding="utf-8")
        exe = headless.build_test("library_check", [
            "tests/library/library_check.cpp", "launcher/model/library_catalog.cpp",
            "launcher/model/library.cpp", "launcher/model/json.cpp",
            "src/util/https.cpp", "src/util/spawn.cpp", "src/util/update_check.cpp",
            "src/platform/touch/touch_json.cpp",
        ], out_dir=tmp, includes=["launcher", tmp], flags=("-std=c++20", "-O1", "-Wall"), libs=["-pthread"] if os.name != "nt" else [])
        env = dict(os.environ, SA_HOME_DEFAULT=str(folder / "home"))
        return subprocess.call([exe], env=env)


if __name__ == "__main__":
    sys.exit(main())
