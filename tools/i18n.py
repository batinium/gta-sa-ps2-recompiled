#!/usr/bin/env python3
"""The launcher's translations (launcher/core/i18n.h).

  i18n.py extract    rewrite launcher/lang/en.lang: every text the code passes to tr() / trf() / trn() / TR_NOOP()
  i18n.py check      every language file against the code: texts it lacks, texts the code no longer has, {0} {1}
                     placeholders that differ from the English, a line without a tab
  i18n.py check --allow-missing   the same, but texts a language lacks are only listed (the old behaviour)
  i18n.py stats      per language: how many texts are translated

The English text in the code is the key. A language file is "English<TAB>Translation" per line (\\n \\t \\\\ escapes)
with "@code" and "@name" lines on top. Exit 1 when `check` finds a problem: a text a language lacks (a new tr() text needs
its translation in every language file; a name or version that stays the same is written twice, "fmt 12.1.0<TAB>fmt 12.1.0"),
a placeholder that differs, a line without a tab. Unused texts are only listed."""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAUNCHER = os.path.join(ROOT, "launcher")
LANG = os.path.join(LAUNCHER, "lang")
STR = r'((?:L?"(?:[^"\\]|\\.)*"\s*)+)'
PATTERNS = [re.compile(r"\b(?:tr|trf|TR_NOOP)\(\s*" + STR), re.compile(r"\btrn\(\s*" + STR + r",\s*" + STR)]


def decode(literals):
    """Adjacent C string literals to one text."""
    out = bytearray()
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', literals):
        s, i = m.group(1), 0
        while i < len(s):
            c = s[i]
            if c == "\\" and i + 1 < len(s):
                n = s[i + 1]
                if n == "x":
                    j = i + 2
                    while j < len(s) and j < i + 4 and s[j] in "0123456789abcdefABCDEF":
                        j += 1
                    out.append(int(s[i + 2:j], 16))
                    i = j
                    continue
                out += {"n": b"\n", "t": b"\t", '"': b'"', "\\": b"\\", "'": b"'", "r": b"\r"}.get(n, n.encode())
                i += 2
                continue
            out += c.encode("utf-8")
            i += 1
    return out.decode("utf-8", "replace")


def sources():
    for ext in ("cpp", "mm", "h"):
        for p in glob.glob(os.path.join(LAUNCHER, "**", "*." + ext), recursive=True):
            if os.sep + "lang" + os.sep not in p and not p.endswith("i18n.h"):
                yield p


def first_argument(text, start):
    """The text of a call's first argument from just after its "(" (balanced, string literals skipped)."""
    depth, i, n = 0, start, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            i += 1
            while i < n and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                break
            depth -= 1
        elif c == "," and depth == 0:
            break
        i += 1
    return text[start:i]


def extract():
    found = {}
    for p in sorted(sources()):
        text = open(p, encoding="utf-8").read()
        # tr(cond ? "a" : "b"): every literal of the first argument
        for m in re.finditer(r"\b(?:tr|trf)\(", text):
            arg = first_argument(text, m.end())
            if "?" in arg:
                for lit in re.finditer(STR, arg.split("?", 1)[1]):  # the condition's own literals are not texts
                    key = decode(lit.group(1))
                    if key.strip() and not re.fullmatch(r"[a-z_]+", key):  # not whitespace, not a code id
                        found.setdefault(key, os.path.relpath(p, ROOT))
        for pat in PATTERNS:
            for m in pat.finditer(text):
                for g in m.groups():
                    key = decode(g)
                    if key:
                        found.setdefault(key, os.path.relpath(p, ROOT))
    return found


def esc(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")


def unesc(s):
    out, i = "", 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            out += {"n": "\n", "t": "\t"}.get(s[i + 1], s[i + 1])
            i += 2
        else:
            out += s[i]
            i += 1
    return out


def read_lang(path):
    info, lines, bad = {}, {}, []
    for n, line in enumerate(open(path, encoding="utf-8").read().split("\n"), 1):
        line = line.rstrip("\r")
        if not line or line.startswith("#"):
            continue
        if line.startswith("@"):
            k, _, v = line[1:].partition(" ")
            info[k] = v
        elif "\t" in line:
            k, _, v = line.partition("\t")
            if v:
                lines[unesc(k)] = unesc(v)
        else:
            bad.append(n)
    return info, lines, bad


def placeholders(s):
    return sorted(re.findall(r"\{\d*\}", s))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    cmd = args[0] if args else "check"
    allow_missing = "--allow-missing" in sys.argv[1:]
    found = extract()
    if cmd == "extract":
        os.makedirs(LANG, exist_ok=True)
        with open(os.path.join(LANG, "en.lang"), "w", encoding="utf-8", newline="\n") as f:
            f.write("# The template: every text of the launcher (tools/i18n.py extract). Copy it to <code>.lang, set @code and\n"
                    "# @name, and write the translation after the tab. Keep {0} {1} where the English has them.\n@code en\n@name English\n")
            for k in sorted(found):
                f.write(esc(k) + "\t\n")
        print("%d texts -> launcher/lang/en.lang" % len(found))
        return 0
    problems = 0
    for path in sorted(glob.glob(os.path.join(LANG, "*.lang"))):
        info, lines, bad = read_lang(path)
        code = info.get("code", "?")
        if code == "en":
            continue
        missing = [k for k in found if k not in lines]
        unused = [k for k in lines if k not in found]
        wrong = [k for k in lines if k in found and placeholders(k) != placeholders(lines[k])]
        if cmd == "stats":
            print("%-8s %-14s %4d / %d translated" % (code, info.get("name", ""), len(found) - len(missing), len(found)))
            continue
        print("%s (%s): %d translated, %d missing, %d unused" % (code, os.path.basename(path), len(found) - len(missing), len(missing), len(unused)))
        for n in bad:
            print("  line %d has no tab" % n)
        for k in wrong:
            print("  placeholders differ: %r -> %r" % (k, lines[k]))
        for k in missing[:20]:
            print("  missing: %r (%s)" % (k, found[k]))
        if len(missing) > 20:
            print("  ... and %d more missing" % (len(missing) - 20))
        for k in unused[:10]:
            print("  unused: %r" % k)
        problems += len(bad) + len(wrong) + (0 if allow_missing else len(missing))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
