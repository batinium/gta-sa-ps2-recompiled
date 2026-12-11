#!/usr/bin/env python3
"""The manual-setup manifest: what the project downloads, in one list, and what is made from it.

    python3 tools/gen_offline_setup.py            rewrite docs/OFFLINE_SETUP.md and launcher/model/offline_data.h
    python3 tools/gen_offline_setup.py --check    exit 1 when either is out of date, or the manifest disagrees with the
                                                  pins in the tools (toolchain.py, deps.py, android_pins.py); no network

launcher/data/offline_manifest.json is the one list. Each entry is a download an antivirus or a proxy can block: the launcher's
"Manual setup" page shows it (copy the URL, open the folder, check that the file is there), docs/OFFLINE_SETUP.md prints it,
and tools/toolchain.py, tools/android_deps.py and tools/android_env.py use a file put in its folder instead of downloading.

Fields: id, group (tools, libs, phone, update), title, why, needs (who needs it), url, filename (what the browser saves),
sha256 (hex, or ""), size (bytes, 0 unknown; approx: only about), targetDir ({build} the data folder, {root} the source folder,
{android} <data>/android, {sdk} the Android SDK, {downloads} the Downloads folder), marker (a path under targetDir that is
there when the step is done: the file itself, or what it unpacks to), kind (archive: a file that is put in targetDir as it is;
folder: unpacked into targetDir; page: instructions, no single file), extractSteps (what to do after the download),
platforms (windows, macos, linux, linux-x86_64, linux-aarch64, android, ios), required (the build needs it on a bare computer).
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MANIFEST = os.path.join(ROOT, "launcher", "data", "offline_manifest.json")
DOC = os.path.join(ROOT, "docs", "OFFLINE_SETUP.md")
HEADER = os.path.join(ROOT, "launcher", "model", "offline_data.h")
GROUPS = [("tools", "Build tools"), ("libs", "Libraries the build compiles"), ("phone", "Android build tools (only to build the phone app)"),
          ("update", "Updates")]
PLATFORMS = {"windows", "macos", "linux", "linux-x86_64", "linux-aarch64", "android", "ios"}
KINDS = {"archive", "folder", "page"}
FIELDS = ["id", "group", "title", "why", "needs", "url", "filename", "sha256", "size", "approx", "targetDir", "marker", "kind",
          "extractSteps", "platforms", "required"]
TOKENS = {"{build}": "<data>", "{root}": "<source>", "{android}": "<data>/android", "{sdk}": "<Android SDK>", "{downloads}": "<Downloads>"}


def load():
    with open(MANIFEST, encoding="utf-8") as f:
        return json.load(f)["entries"]


def problems_in(entries):
    out = []
    seen = set()
    for e in entries:
        i = e.get("id", "?")
        if set(e) != set(FIELDS):
            out.append("%s: fields differ from %s (extra %s, missing %s)" % (i, "the list", sorted(set(e) - set(FIELDS)), sorted(set(FIELDS) - set(e))))
            continue
        if i in seen or not re.fullmatch(r"[a-z0-9_-]+", i):
            out.append("%s: id is duplicated or not lower-case words" % i)
        seen.add(i)
        if e["group"] not in dict(GROUPS):
            out.append("%s: unknown group %s" % (i, e["group"]))
        if e["kind"] not in KINDS:
            out.append("%s: unknown kind %s" % (i, e["kind"]))
        if not e["platforms"] or not set(e["platforms"]) <= PLATFORMS:
            out.append("%s: platforms %s" % (i, e["platforms"]))
        if not e["url"].startswith("https://"):
            out.append("%s: url is not https" % i)
        if e["sha256"] and not re.fullmatch(r"[0-9a-f]{64}", e["sha256"]):
            out.append("%s: sha256 is not 64 hex digits" % i)
        if not any(t in e["targetDir"] for t in TOKENS):
            out.append("%s: targetDir has no known {token}" % i)
        for k in ("title", "why", "needs", "filename", "targetDir", "extractSteps"):
            if not e[k].strip():
                out.append("%s: %s is empty" % (i, k))
        if e["kind"] != "page" and not e["marker"]:
            out.append("%s: no marker (what is there when it is done)" % i)
    return out


def pins_problems(entries):
    """The manifest against the pins the tools download by (no network)."""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import android_pins as ap
    import deps
    import toolchain as tc
    by_id = {e["id"]: e for e in entries}
    out = []

    def want(i, **fields):
        e = by_id.get(i)
        if not e:
            out.append("%s: no entry for something the tools download" % i)
            return
        for k, v in fields.items():
            if e[k] != v:
                out.append("%s: %s is %r, the tools have %r" % (i, k, e[k], v))

    for key, (url, sha, folder) in tc.CMAKE_DOWNLOADS.items():
        want("cmake-" + key, url=url, sha256=sha, filename=url.rsplit("/", 1)[1])
        if not by_id.get("cmake-" + key, {"marker": ""})["marker"].startswith(folder + "/"):
            out.append("cmake-%s: marker is not inside the folder %s" % (key, folder))
    for key, (url, sha, folder) in tc.NINJA_DOWNLOADS.items():
        want("ninja-" + key, url=url, sha256=sha, filename=url.rsplit("/", 1)[1])
    url, sha, folder = tc.LLVM_MINGW_DOWNLOADS["windows"]
    want("llvm-mingw", url=url, sha256=sha)
    for p in ("windows", "linux", "macos"):
        libs, ffmpeg = deps.declared(p)
        for d in libs:
            e = by_id.get("lib-" + d["name"].lower())
            if not e or p not in e["platforms"]:
                out.append("lib-%s: missing, or not listed for %s" % (d["name"].lower(), p))
            elif d["name"] != "nlohmann_json" and not e["url"].endswith("/refs/tags/%s.zip" % d["tag"]):
                out.append("lib-%s: url is not the zip of tag %s" % (d["name"].lower(), d["tag"]))
            elif d["name"] == "nlohmann_json":
                want("lib-nlohmann_json", sha256=deps.HASHES["json.tar.xz@%s" % d["tag"]])
        if ffmpeg:
            want("ffmpeg-" + p, url=ffmpeg["url"], filename=ffmpeg["file"])
    sdl = [d for d in deps.declared("macos")[0] if d["name"] == "SDL3"][0]
    want("ios-sdl", url="https://github.com/libsdl-org/SDL/archive/refs/tags/%s.zip" % sdl["tag"], filename="SDL-%s.zip" % sdl["tag"])  # tools/ios.py SDL_TAG
    # [sa] the optional NVIDIA Streamline SDK (DLSS): tools/deps.py STREAMLINE
    want("streamline-windows", url=deps.STREAMLINE["url"], filename=deps.STREAMLINE["file"], size=deps.STREAMLINE["size"],
         sha256=deps.HASHES[deps.STREAMLINE["file"]])
    want("android-gradle", url=ap.GRADLE_URL, sha256=ap.GRADLE_SHA256)
    want("android-cmdline", filename="commandlinetools-*-%s_latest.zip" % ap.CMDLINE_TOOLS_BUILD,
         url="https://dl.google.com/android/repository/commandlinetools-win-%s_latest.zip" % ap.CMDLINE_TOOLS_BUILD,
         marker="../sdk/cmdline-tools/%s/bin/sdkmanager" % ap.CMDLINE_TOOLS_VERSION)
    for name, (url, tag, commit) in ap.SOURCES.items():
        want("android-" + name.lower(), url=url[:-4] + "/archive/%s.zip" % commit)
    want("android-libadrenotools", url=ap.ADRENOTOOLS[0][:-4] + "/archive/%s.zip" % ap.ADRENOTOOLS[2])
    for e in entries:
        if e["group"] == "libs" and e["id"].startswith("lib-") and e["id"][4:] not in {n.lower() for p in ("windows", "linux", "macos") for n in [d["name"] for d in deps.declared(p)[0]]}:
            out.append("%s: not a library the builds fetch any more" % e["id"])
    return out


def size_text(e):
    if not e["size"]:
        return "not listed"
    mb = e["size"] / 1e6
    return ("about " if e["approx"] else "") + ("%.1f MB" % mb if mb < 10 else "%d MB" % round(mb))


def where(e):
    d = e["targetDir"]
    for t, text in TOKENS.items():
        d = d.replace(t, text)
    return d


def doc_text(entries):
    L = []
    w = L.append
    w("# Manual setup (when downloads are blocked)")
    w("")
    w("<!-- Generated by tools/gen_offline_setup.py from launcher/data/offline_manifest.json. Do not edit by hand. -->")
    w("")
    w("If your antivirus, your company or school network, or a proxy blocks the launcher's downloads (a certificate error, "
      "\"SSL\", \"could not resolve host\", a download that stops), download the files below in a browser and put them in the "
      "folder named for each one. The next build finds them and does not go online for them. The launcher's **Manual setup** "
      "page (Settings, Logs, Setup's build-tools step and every failed download link to it) lists the same files with a "
      "button to copy each address, open its folder and check that the file is there.")
    w("")
    w("Nothing here is needed when the downloads work. Most people need only the entries marked *needed*, for the system they use.")
    w("")
    w("## The folders")
    w("")
    w("| Name below | macOS | Windows | Linux |")
    w("| --- | --- | --- | --- |")
    w("| `<data>` | `~/Library/Application Support/GTASARecompiled` | `%LOCALAPPDATA%\\GTASARecompiled` | `~/.local/share/gta-sa-recompiled` |")
    w("| `<source>` | `<data>/source` | `<data>\\source` | `<data>/source` |")
    w("| `<data>/android` | `<data>/android` | `<data>\\android` | `<data>/android` |")
    w("")
    w("Created by hand? Make the folder if it does not exist yet. If you build from a git clone, `<data>` is the clone's `build/` "
      "folder, `<source>` is the clone itself and `<data>/android` is `build/android`. The launcher's **Open folder** button opens the right "
      "one for your setup. SHA-256 is a checksum: when one is listed, the launcher (and the build) compare the file with it, "
      "and a file that differs is not used (a blocked download often arrives cut short or replaced by a web page).")
    w("")
    for g, title in GROUPS:
        items = [e for e in entries if e["group"] == g]
        if not items:
            continue
        w("## " + title)
        w("")
        for e in items:
            w("### %s" % e["title"])
            w("")
            w(e["why"])
            w("")
            w("- **id**: `%s`   **for**: %s%s" % (e["id"], ", ".join(e["platforms"]), "   **needed**" if e["required"] else ""))
            w("- **who needs it**: %s" % e["needs"])
            w("- **download**: <%s>" % e["url"])
            w("- **saved as**: `%s`   **size**: %s" % (e["filename"], size_text(e)))
            if e["sha256"]:
                w("- **SHA-256**: `%s`" % e["sha256"])
            w("- **put it in**: `%s`" % where(e))
            w("- **then**: %s" % e["extractSteps"])
            w("- **done when**: " + ("`%s` exists" % e["marker"] if e["marker"] else "(nothing the launcher can check)"))
            w("")
    w("## What the tools do with these files")
    w("")
    w("- Build tools (`<data>/build-tools`): `tools/toolchain.py` uses an archive that is already there when its SHA-256 is the pinned one, and unpacks it.")
    w("- Libraries (`<source>/deps/<Name>`): a folder there replaces the library's download (`tools/deps.py`, FETCHCONTENT_SOURCE_DIR). FFmpeg's archive is read from `deps/`.")
    w("- Android (`<data>/android`): `tools/android_deps.py` adopts a GitHub zip of the pinned commit unzipped into `deps/`; `tools/android_env.py` unpacks a JDK or command-line tools archive saved in `env/downloads/`.")
    w("- Another way for everything at once: on a computer that can download, run `python3 tools/deps.py fetch DIR` (add `--platform android` for the phone libraries) and copy DIR to `<source>/deps`.")
    w("")
    return "\n".join(L)


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def header_text(entries):
    L = ["// GENERATED by tools/gen_offline_setup.py from launcher/data/offline_manifest.json: do not edit by hand.",
         "// The downloads an antivirus or proxy can block, for the Manual setup page (screens/offline_page.cpp, model/offline.h).",
         "#pragma once", "", '#include "core/i18n.h"', "", "namespace launcher::offline", "{",
         "    struct EntryData", "    {",
         "        const char *id, *group, *title, *why, *needs, *url, *filename, *sha256;",
         "        long long size;",
         "        bool approx;",
         "        const char *targetDir, *marker, *kind, *extractSteps, *platforms; // platforms: words separated by spaces",
         "        bool required;", "    };", "", "    inline constexpr EntryData kEntries[] = {"]
    for e in entries:
        t = lambda k: "TR_NOOP(%s)" % c_string(e[k])
        L.append("        {%s, %s, %s, %s, %s, %s, %s, %s, %dLL, %s, %s, %s, %s, %s, %s, %s}," % (
            c_string(e["id"]), c_string(e["group"]), t("title"), t("why"), t("needs"), c_string(e["url"]), c_string(e["filename"]),
            c_string(e["sha256"]), e["size"], "true" if e["approx"] else "false", c_string(e["targetDir"]), c_string(e["marker"]),
            c_string(e["kind"]), t("extractSteps"), c_string(" ".join(e["platforms"])), "true" if e["required"] else "false"))
    L += ["    };", "    inline constexpr int kEntryCount = sizeof(kEntries) / sizeof(kEntries[0]);", "}", ""]
    return "\n".join(L)


def read(path):
    try:
        with open(path, encoding="utf-8", newline="") as f:
            return f.read()
    except OSError:
        return None


def main():
    entries = load()
    bad = problems_in(entries)
    if not bad:
        bad += pins_problems(entries)
    if bad:
        print("\n".join("[offline] " + b for b in bad))
        return 1
    want = {DOC: doc_text(entries), HEADER: header_text(entries)}
    if "--check" in sys.argv:
        stale = [os.path.relpath(p, ROOT) for p, t in want.items() if read(p) != t]
        for p in stale:
            print("[offline] %s is out of date: run python3 tools/gen_offline_setup.py" % p)
        if not stale:
            print("[offline] manifest, docs/OFFLINE_SETUP.md and launcher/model/offline_data.h agree (%d entries)" % len(entries))
        return 1 if stale else 0
    for p, t in want.items():
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(t)
        print("[offline] wrote " + os.path.relpath(p, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
