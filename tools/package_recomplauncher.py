#!/usr/bin/env python3
"""The downloads RecompLauncher installs: the committed source with recomplauncher.json at the top. No game code or data.
The Windows one also has Python and the libraries of the first build (tools/package_bundle.py makes it).

    python3 tools/package_recomplauncher.py [--out DIR] [--ref HEAD]

Writes <name>-<VERSION>-Windows-x64.zip, ...-Linux-x64.tar.gz and ...-Linux-arm64.tar.gz (the last two have the
same files) into DIR (build/recomplauncher-dist). A game with a plain source zip gives RecompLauncher that one, under the names of
tools/games/<game>.json (tools/package_source.py). Of this project only what `git archive REF` holds goes in, so nothing uncommitted,
ignored or local does; run it in a clone of the public repository. It stops if a file looks like game data or a package.
Nothing is uploaded.
"""
import io
import os
import sys
import tarfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import games  # noqa: E402
import package_source  # noqa: E402

ROOT = games.ROOT
# what the development tree has and the public one does not
LEFT_OUT = ("internal", ".claude", "docs/media", "docs/trailer", "tools/trailer", "docs/HELPERS.md")


def left_out(name):
    return any(name == p or name.startswith(p + "/") for p in LEFT_OUT)


def flat_tree(ref, game):
    """[(name, mode, bytes)] of the committed tree that a flat package holds."""
    return package_source.committed_tree(game, ref, left_out)


def main(argv=None):
    ap = games.package_options(__doc__, "build/recomplauncher-dist, or the source zip's own")
    ap.add_argument("--cache", default=os.path.join(ROOT, "build", "bundle-cache"), help="where the packed downloads are kept")
    a = ap.parse_args(argv)
    game = games.only_game(a.game)
    if not game["recomplauncher"]:
        sys.exit("package: RecompLauncher has no entry for %s (tools/games/%s.json)" % (game["name"], game["id"]))
    if game["packages"].get("source"):
        package_source.main(["--ref", a.ref] + (["--out", a.out] if a.out else []))
        return
    a.out = a.out or os.path.join(ROOT, "build", "recomplauncher-dist")
    files = flat_tree(a.ref, game)
    version = package_source.version_of(files)
    tars = [os.path.join(a.out, game.asset(end, version)) for end in game["packages"].get("tar", [])]  # the source builds on either processor;
    os.makedirs(a.out, exist_ok=True)                                                          # the name says whose entry it is
    import package_bundle  # it imports this module
    package_bundle.package_for("windows", a.ref, os.path.abspath(a.out), os.path.abspath(a.cache), game=game)
    for path in tars:
        with tarfile.open(path, "w:gz") as t:
            for name, mode, data in files:
                info = tarfile.TarInfo(name)
                info.size, info.mode, info.mtime = len(data), mode, 1577836800
                t.addfile(info, io.BytesIO(data))
    for path in tars:
        print("package: %s (%d files, %.1f MB)" % (path, len(files), os.path.getsize(path) / (1 << 20)))


if __name__ == "__main__":
    main()
