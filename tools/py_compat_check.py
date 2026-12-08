#!/usr/bin/env python3
"""Does every Python tool still run on the oldest Python start.sh accepts (3.8)? macOS' own python3 is 3.9.6.

    /usr/bin/python3 tools/py_compat_check.py [file.py ...]     (default: every tracked .py outside internal/)

Reads the sources, runs none of them. The older the interpreter that runs this, the more it sees:
  - syntax: compile() here, and the parser's 3.8 mode
  - imports and stdlib names (`import tomllib`, `from datetime import UTC`, `hashlib.file_digest`) looked up in THIS
    interpreter's standard library
  - on any interpreter: newer methods / keyword arguments, `X | Y` and `list[str]` annotations that are evaluated,
    and standard-library modules and names added after 3.8
A deliberate use behind a version or hasattr() test carries `py-ok: <reason>` on its line.
"""
import ast
import importlib
import importlib.util
import os
import subprocess
import sys
import warnings

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OLDEST = (3, 8)

# what 3.8 does not have, for the interpreters that cannot tell by looking (all of them: there is no 3.8 around)
NEW_MODULES = {"graphlib": "3.9", "zoneinfo": "3.9", "tomllib": "3.11", "wsgiref.types": "3.11"}
NEW_NAMES = {
    "functools.cache": "3.9", "math.lcm": "3.9", "math.nextafter": "3.9", "os.waitstatus_to_exitcode": "3.9",
    "random.randbytes": "3.9", "asyncio.to_thread": "3.9", "argparse.BooleanOptionalAction": "3.9",
    "itertools.pairwise": "3.10", "typing.TypeAlias": "3.10", "typing.ParamSpec": "3.10", "sys.stdlib_module_names": "3.10",
    "contextlib.chdir": "3.11", "datetime.UTC": "3.11", "enum.StrEnum": "3.11", "hashlib.file_digest": "3.11",
    "typing.Self": "3.11", "itertools.batched": "3.12",
}
NEW_METHODS = {"removeprefix": "3.9", "removesuffix": "3.9", "is_relative_to": "3.9", "with_stem": "3.9",
               "bit_count": "3.10", "hardlink_to": "3.10"}
NEW_KEYWORDS = {("zip", "strict"): "3.10", ("write_text", "newline"): "3.10", ("glob", "root_dir"): "3.10",
                ("rmtree", "onexc"): "3.12", ("rmtree", "dir_fd"): "3.11", ("extractall", "filter"): "3.12",
                ("extract", "filter"): "3.12", ("TemporaryDirectory", "ignore_cleanup_errors"): "3.10",
                ("ZipFile", "metadata_encoding"): "3.11", ("shutdown", "cancel_futures"): "3.9",
                ("basicConfig", "encoding"): "3.9"}
BUILTIN_GENERICS = {"list", "dict", "set", "tuple", "frozenset", "type"}
# modules that are not there on every platform or install: not a version question
OPTIONAL = {"msvcrt", "winreg", "_winapi", "winsound", "fcntl", "termios", "pwd", "grp", "resource", "tty", "pty",
            "readline", "lzma", "bz2", "ssl", "tkinter", "_ctypes", "ctypes", "posix", "nt", "syslog",
            "PIL", "numpy", "capstone"}


def tracked_python():
    try:
        out = subprocess.run(["git", "-C", ROOT, "ls-files", "-z", "--cached", "--others", "--exclude-standard", "*.py"],
                             capture_output=True, check=True).stdout.decode("utf-8")
        files = [f for f in out.split("\0") if f]
    except (OSError, subprocess.CalledProcessError):
        files = []
    if not files:  # a source download without git
        for top in ("tools", "tests", "launcher"):
            for base, _, names in os.walk(os.path.join(ROOT, top)):
                files += [os.path.relpath(os.path.join(base, n), ROOT) for n in names if n.endswith(".py")]
    return sorted(os.path.join(ROOT, f) for f in files
                  if not f.startswith("internal/") and os.path.isfile(os.path.join(ROOT, f)))


def local_modules(files):
    names = set()
    for f in files:
        names.add(os.path.splitext(os.path.basename(f))[0])
        names.add(os.path.basename(os.path.dirname(f)))
    return names


_stdlib = {}


def stdlib(name):
    """The standard-library module `name` of this interpreter: the module, None when it is not here, False for a module
    that is somebody's package (not judged)."""
    if name not in _stdlib:
        try:
            spec = importlib.util.find_spec(name)
            if spec is None:
                _stdlib[name] = None
            elif "site-packages" in (spec.origin or "") or "dist-packages" in (spec.origin or ""):
                _stdlib[name] = False
            else:
                with warnings.catch_warnings():
                    warnings.simplefilter("ignore")
                    _stdlib[name] = importlib.import_module(name)
        except (ImportError, ValueError):
            _stdlib[name] = None
    return _stdlib[name]


def annotations(tree):
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            a = node.args
            for arg in a.posonlyargs + a.args + a.kwonlyargs + [a.vararg, a.kwarg]:
                if arg is not None and arg.annotation is not None:
                    yield arg.annotation
            if node.returns is not None:
                yield node.returns
        elif isinstance(node, ast.AnnAssign):
            yield node.annotation


def check(path, local, imports_here=True):
    """[(line, text)] for one file."""
    with open(path, "rb") as f:
        src = f.read()
    try:
        compile(src, path, "exec", dont_inherit=True)
        tree = ast.parse(src, path, feature_version=OLDEST)
    except SyntaxError as e:
        return [(e.lineno or 0, "syntax error for Python %d.%d: %s" % (OLDEST[0], OLDEST[1], e.msg))]
    lines = src.decode("utf-8", "replace").split("\n")
    found = []

    def say(node, text):
        if "py-ok:" not in lines[node.lineno - 1]:
            found.append((node.lineno, text))

    future = any(isinstance(n, ast.ImportFrom) and n.module == "__future__" and any(a.name == "annotations" for a in n.names)
                 for n in tree.body)
    if not future:
        for ann in annotations(tree):
            for n in ast.walk(ann):
                if isinstance(n, ast.BinOp) and isinstance(n.op, ast.BitOr):
                    say(n, "`X | Y` annotation needs Python 3.10 (add `from __future__ import annotations`)")
                elif isinstance(n, ast.Subscript) and isinstance(n.value, ast.Name) and n.value.id in BUILTIN_GENERICS:
                    say(n, "`%s[...]` annotation needs Python 3.9 (add `from __future__ import annotations`)" % n.value.id)

    aliases = {}  # name in this file -> module it is bound to

    def module(node, name):
        top = name.split(".")[0]
        if name in NEW_MODULES:
            say(node, "module %s needs Python %s" % (name, NEW_MODULES[name]))
        elif imports_here and top not in local and top not in OPTIONAL and stdlib(name) is None:
            say(node, "module %s is not in Python %d.%d" % ((name,) + sys.version_info[:2]))

    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for a in node.names:
                module(node, a.name)
                aliases[a.asname or a.name.split(".")[0]] = a.name if a.asname else a.name.split(".")[0]
        elif isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
            module(node, node.module)
            for a in node.names:
                full = node.module + "." + a.name
                if full in NEW_NAMES:
                    say(node, "%s needs Python %s" % (full, NEW_NAMES[full]))
                elif imports_here and node.module.split(".")[0] not in local and a.name != "*":
                    m = stdlib(node.module)
                    if m and not hasattr(m, a.name) and stdlib(full) is None:
                        say(node, "%s is not in Python %d.%d" % ((full,) + sys.version_info[:2]))

    for node in ast.walk(tree):
        if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name) and node.value.id in aliases:
            name = aliases[node.value.id]
            full = name + "." + node.attr
            if full in NEW_NAMES:
                say(node, "%s needs Python %s" % (full, NEW_NAMES[full]))
            elif imports_here and name.split(".")[0] not in local and name.split(".")[0] not in OPTIONAL:
                m = stdlib(name)
                # os, signal, subprocess ... differ by platform: only names no platform explains are left to the table
                if m and not hasattr(m, node.attr) and name not in ("os", "signal", "subprocess", "socket", "time", "select"):
                    say(node, "%s is not in Python %d.%d" % ((full,) + sys.version_info[:2]))
        if isinstance(node, ast.Call):
            f = node.func
            called = f.attr if isinstance(f, ast.Attribute) else f.id if isinstance(f, ast.Name) else ""
            if isinstance(f, ast.Attribute) and called in NEW_METHODS:
                say(node, ".%s() needs Python %s" % (called, NEW_METHODS[called]))
            for k in node.keywords:
                if (called, k.arg) in NEW_KEYWORDS:
                    say(node, "%s(%s=) needs Python %s" % (called, k.arg, NEW_KEYWORDS[(called, k.arg)]))
    return sorted(set(found))


def main(argv):
    files = tracked_python()
    local = local_modules(files)
    picked = [os.path.abspath(a) for a in argv] or files
    bad = 0
    for path in picked:
        for line, text in check(path, local):
            print("%s:%d: %s" % (os.path.relpath(path, ROOT), line, text))
            bad += 1
    print("py_compat_check: %d files with Python %d.%d.%d, %d problem(s)" % ((len(picked),) + sys.version_info[:3] + (bad,)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
