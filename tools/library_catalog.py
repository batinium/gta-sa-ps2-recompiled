#!/usr/bin/env python3
"""Inspect the portable launcher catalog and starter metadata. Never builds or runs a game.

    python3 tools/library_catalog.py
    python3 tools/library_catalog.py --profile tools/templates/game-profile.json

The profile check covers only the catalog-facing subset of tools/games/<game>.json.
A passing metadata check does not establish disc, recompiler or runtime support.
"""
import argparse
import json
from pathlib import Path, PurePosixPath
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
ID = re.compile(r"[a-z][a-z0-9_-]{0,63}\Z")
REPO = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*/[A-Za-z0-9_-][A-Za-z0-9_.-]*\Z")
PROGRAM = re.compile(r"[A-Za-z][A-Za-z0-9_-]*\Z")


def relative(value):
    if not isinstance(value, str) or not value or "\\" in value or ":" in value:
        return False
    path = PurePosixPath(value)
    return not path.is_absolute() and all(p not in (".", "..") for p in value.split("/"))


def profile_errors(profile):
    errors = []
    if not isinstance(profile, dict):
        return ["profile must be an object"]
    for key in ("id", "name", "product", "repository", "version_file", "launcher"):
        if not isinstance(profile.get(key), str) or not profile[key].strip():
            errors.append("missing or invalid " + key)
    if not ID.fullmatch(str(profile.get("id", ""))):
        errors.append("invalid id")
    repo = str(profile.get("repository", ""))
    if not REPO.fullmatch(repo) or ".." in repo:
        errors.append("invalid repository")
    if not relative(profile.get("version_file")):
        errors.append("version_file must be a relative source path")
    if not PROGRAM.fullmatch(str(profile.get("launcher", ""))):
        errors.append("invalid launcher")
    for key in ("launcher_command", "discs"):
        value = profile.get(key)
        if not isinstance(value, list) or not value or not all(isinstance(s, str) and s.strip() for s in value):
            errors.append("invalid " + key)
    return errors


def catalog_errors(data):
    errors = []
    if not isinstance(data, dict) or data.get("schema") != 1:
        return ["unsupported catalog schema"]
    projects, titles = data.get("projects"), data.get("titles")
    if not isinstance(projects, dict) or not isinstance(titles, list) or not titles:
        return ["catalog needs projects and titles"]
    for project, item in projects.items():
        if not ID.fullmatch(project) or not isinstance(item, dict):
            errors.append("invalid project " + project)
            continue
        if not REPO.fullmatch(str(item.get("repository", ""))) or ".." in str(item.get("repository", "")):
            errors.append(project + ": invalid repository")
        if not PROGRAM.fullmatch(str(item.get("launcher", ""))) or not relative(item.get("version_file")):
            errors.append(project + ": invalid launcher or version path")
        if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+", str(item.get("android_id", ""))):
            errors.append(project + ": invalid Android app ID")
        if not isinstance(item.get("published"), bool):
            errors.append(project + ": missing release availability")
        if not PROGRAM.fullmatch(item.get("assets", "")):
            errors.append(project + ": invalid release asset prefix")
        path = ROOT / "tools" / "games" / (project + ".json")
        if path.is_file():
            source = json.loads(path.read_text(encoding="utf-8"))
            errors += [project + ": " + e for e in profile_errors(source)]
            for catalog_key, source_key in (("assets", "assets"), ("repository", "repository"), ("launcher", "launcher"), ("version_file", "version_file")):
                if item.get(catalog_key) != source.get(source_key):
                    errors.append(project + ": differs from tools/games in " + catalog_key)
            if item.get("android_id") != source.get("phone", {}).get("id"):
                errors.append(project + ": differs from tools/games in android_id")
    seen = set()
    for item in titles:
        if not isinstance(item, dict):
            errors.append("invalid title")
            continue
        title = str(item.get("id", ""))
        if not ID.fullmatch(title) or title in seen:
            errors.append("invalid or duplicate title " + title)
        seen.add(title)
        if item.get("project") not in projects:
            errors.append(title + ": unknown project")
        if not all(isinstance(item.get(k), str) and item[k].strip() for k in ("name", "group")):
            errors.append(title + ": missing display text")
        if type(item.get("color")) is not int or not 0 <= item["color"] <= 0xffffff:
            errors.append(title + ": invalid color")
        if type(item.get("art")) is not int or not 0 <= item["art"] <= 3:
            errors.append(title + ": unknown artwork")
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", type=Path, help="check catalog-facing game metadata only")
    args = parser.parse_args()
    path = args.profile or ROOT / "launcher/core/library_catalog.json"
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        errors = profile_errors(data) if args.profile else catalog_errors(data)
    except (OSError, ValueError, TypeError) as exc:
        errors = [str(exc)]
    for error in errors:
        print(error, file=sys.stderr)
    if errors:
        return 1
    print("Metadata valid. Runtime and disc support remain unverified." if args.profile else "Library catalog metadata valid.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
