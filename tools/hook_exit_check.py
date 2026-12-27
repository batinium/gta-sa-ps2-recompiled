#!/usr/bin/env python3
"""Does every way out of every hook in a file end the guest call? A hook that does the work in the function's place must set ctx->pc to $ra.
The generated caller does without, but a call that came through the EE scheduler (a checkpoint at the function's entry) is made again for ever.

    python3 tools/hook_exit_check.py [src/game/sa_timing_physics.cpp ...] [--show]

A way out is good when, before it in its own block or one around it, the original was called (g_orig..., orig(...), or a helper of the file
that takes the original: those are held to the same rule), or pc was set. A text scan: a condition without braces ("if (x) pc = ...;") does not count. Exit 1: one is not."""
import re
import sys

HOOK = re.compile(r"PS2_GUEST_CC void (\w+)\(uint8_t \*[^)]*\)\s*\{")
HELPER = re.compile(r"\bvoid (\w+)\([^)]*RecompiledFunction orig[^)]*\)\s*\{")
SETTER = re.compile(r"\bvoid (\w+)\(R5900Context \*ctx\)\s*\{")
TOKEN = re.compile(r"\{|\}|;")


def body(text, start):
    depth, i = 1, start
    while depth:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
    return text[start:i - 1]


def bad_exits(code, ends):
    """the statements that leave the hook before the call was ended"""
    done, bare, out, last = [False], [], [], 0
    for m in TOKEN.finditer(code):
        part, last = code[last:m.start()], m.end()
        flat = " ".join(part.split())
        free = not re.match(r"(?:else\b|if\b|for\b|while\b|switch\b)", flat)  # not under a condition without braces
        ended = bool(ends.search(part))
        if re.search(r"\breturn\b", part) and m[0] == ";" and not (ended or any(done)):
            out.append(flat + ";")
        if m[0] == "{":
            done.append(False)
            bare.append(not flat)
        elif m[0] == "}":
            inner = done.pop()
            done[-1] = (bare.pop() and inner) or done[-1]  # a block without a condition always runs
        elif ended and free:
            done[-1] = True
    if not done[0] and not re.search(r"\breturn [^;]*;\s*$", code):
        out.append("the end")
    return out


def main():
    show = "--show" in sys.argv
    files = [a for a in sys.argv[1:] if not a.startswith("--")] or ["src/game/sa_timing_physics.cpp"]
    hooks = bad = 0
    for path in files:
        with open(path, encoding="utf-8") as fh:
            text = re.sub(r"//[^\n]*", "", fh.read())
        helpers = list(HELPER.finditer(text))
        setters = [m for m in SETTER.finditer(text) if "ctx->pc =" in body(text, m.end())]
        ends = re.compile(r"\bg_orig\w+\(|->pc\s*=[^=]|\b(?:%s)\(" % "|".join(["orig"] + [m[1] for m in helpers + setters]))
        for m in list(HOOK.finditer(text)) + helpers + setters:
            hooks += 1
            exits = bad_exits(body(text, m.end()), ends)
            bad += bool(exits)
            if exits or show:
                print("%s %s: %s" % (path, m[1], "; ".join(exits) or "ok"))
    print("%d hooks and helpers, %d with a way out that does not end the call" % (hooks, bad))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
