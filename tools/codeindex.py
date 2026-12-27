#!/usr/bin/env python3
"""Index of the hand-written code: functions, declarations and constants with file:line, signature, the comment above
and search tags. Shared by tools/find_helper.py (search), tools/check_duplicates.py (clone gate) and tools/guestfn.py.

    python3 tools/codeindex.py [--rebuild] [--stats]

No compiler needed: C / C++ / Objective-C++ go through a small tokenizer plus a brace-scope scanner (namespaces, classes,
function bodies, initializers); Python goes through the `ast` module. The index is cached per file (mtime + size) in
build/cache/codeindex.pickle, so a second run only reads the files that changed.

Scope (SCOPE_DIRS): src/, launcher/, tools/ (Python and the tool tests), tests/. Not indexed: third_party/,
src/rhi/vulkan/lsfg/ (vendored), generated*/, build/. Untracked files are included (new work shows up before a commit).
load() is that scope (the gates and docs/HELPERS.md use it). load_with_games() adds the games' folders under games/ for searching;
owner_of() says which game a file belongs to, "" for shared code.
Known limits: macros that expand to function heads, and K&R-style C, are not understood; a constructor with a brace
member initializer is indexed, but its body hash may be partial.
"""
import argparse
import array
import ast
import os
import pickle
import re
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE_VERSION = 3
SCOPE_DIRS = ("src", "launcher", "tools", "tests")
C_EXT = (".cpp", ".cc", ".c", ".h", ".hpp", ".mm", ".m", ".inc")
PY_EXT = (".py",)
HEADER_EXT = (".h", ".hpp")
GAMES_DIR = "games"
GAMES = {"sa": "San Andreas", "bully": "Bully", "vcs": "Vice City Stories", "lcs": "Liberty City Stories",
         "stories": "Stories (both cities)"}
# San Andreas' own places (the game folder of the first game, before it moves to games/sa/)
SA_PLACES = ("src/game/", "src/main.cpp", "src/android/", "src/ios/")
EXCLUDE_PARTS = ("/lsfg/", "/third_party/", "/generated", "/build/", "/node_modules/", "/tests/tools/fixtures/")

C_KEYWORDS = frozenset("""if else for while do switch case default break continue return goto struct class union enum typedef
static const constexpr consteval constinit inline extern volatile unsigned signed int char short long float double bool
void auto sizeof alignof true false nullptr NULL new delete this template typename namespace using public private
protected virtual override final operator try catch throw noexcept decltype static_cast reinterpret_cast const_cast
dynamic_cast static_assert friend explicit mutable register thread_local alignas uint8_t uint16_t uint32_t uint64_t
int8_t int16_t int32_t int64_t size_t std string vector""".split())
PY_KEYWORDS = frozenset("""def class return if elif else for while in is not and or None True False lambda pass with yield
except raise global nonlocal assert del try finally import from as break continue self print len range str int float
dict list tuple set bool""".split())
CONTROL = frozenset("if for while switch catch return sizeof alignof decltype static_assert do else case new delete "
                    "throw defined __attribute__ alignas __declspec typeid".split())

# ---- tokenizers -----------------------------------------------------------------------------------------------------
_C_TOK = re.compile(r'''
 (?P<ws>[ \t\r\f\v]+|\n)
|(?P<lc>//[^\n]*)
|(?P<bc>/\*.*?\*/)
|(?P<pp>\#[ \t]*[A-Za-z_]+(?:\\\n|[^\n])*)
|(?P<raw>R"(?P<delim>[^(\s"\\]{0,16})\(.*?\)(?P=delim)")
|(?P<str>(?:u8|[uUL])?"(?:\\.|[^"\\\n])*"|(?:u8|[uUL])?'(?:\\.|[^'\\\n])*')
|(?P<num>0[xX][0-9a-fA-F']+[uUlLzZ]*|0[bB][01']+[uUlL]*|(?:\d[\d']*\.?[\d']*|\.\d+)(?:[eEpP][+-]?\d+)?[fFuUlLzZ]*)
|(?P<id>[A-Za-z_$][A-Za-z0-9_$]*)
|(?P<op>->\*?|::|\.\.\.|<<=|>>=|<=>|<<|>>|\+\+|--|&&|\|\||[=!<>+\-*/%&|^]=|.)
''', re.S | re.X)

_PY_TOK = re.compile(r'''
 (?P<ws>[ \t\r\f\v]+|\n|\\\n)
|(?P<lc>\#[^\n]*)
|(?P<str>(?:[rRbBuUfF]{0,2})(?:"""[\s\S]*?"""|\'\'\'[\s\S]*?\'\'\'|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'))
|(?P<num>0[xX][0-9a-fA-F_]+|0[bBoO][0-9_]+|(?:\d[\d_]*\.?[\d_]*|\.\d+)(?:[eE][+-]?\d+)?[jJ]?)
|(?P<id>[A-Za-z_][A-Za-z0-9_]*)
|(?P<op>\*\*=?|//=?|->|<<=|>>=|<<|>>|[=!<>+\-*/%&|^@:]=|.)
''', re.S | re.X)


class Tok:
    __slots__ = ("k", "s", "line", "pos")

    def __init__(self, k, s, line, pos):
        self.k, self.s, self.line, self.pos = k, s, line, pos

    def __repr__(self):
        return "Tok(%s,%r,%d)" % (self.k, self.s, self.line)


def tokenize(text, lang):
    """-> list of Tok (comments and whitespace dropped). lang: 'c' or 'py'."""
    rx = _C_TOK if lang == "c" else _PY_TOK
    out = []
    line = 1
    for m in rx.finditer(text):
        k = m.lastgroup
        s = m.group()
        if k == "delim":
            k = "raw"
        if k == "ws":
            if s.endswith("\n"):
                line += 1
            continue
        if k in ("lc", "bc"):
            line += s.count("\n")
            continue
        if k == "raw":
            k = "str"
        out.append(Tok(k, s, line, m.start()))
        line += s.count("\n")
    return out


def norm_token(t, lang):
    """The normalized form used by the clone detector: identifiers -> I, numbers -> N, strings -> S, keywords kept."""
    if t.k == "id":
        return t.s if t.s in (C_KEYWORDS if lang == "c" else PY_KEYWORDS) else "I"
    if t.k == "num":
        return "N"
    if t.k == "str":
        return "S"
    if t.k == "pp":
        return "#" + t.s.split()[0].lstrip("#").strip() if t.s.split() else "#"
    return t.s


def token_code(s):
    return zlib.crc32(s.encode("utf-8", "replace"))


# ---- names, tags, synonyms ------------------------------------------------------------------------------------------
_SPLIT = re.compile(r"[A-Z]+(?=[A-Z][a-z])|[A-Z]?[a-z]+|[A-Z]+|\d+")


def split_name(name):
    """'readFile' -> ['read', 'file'], 'rd32' -> ['rd', '32'], 'SA_VISLIST_BASE' -> ['sa', 'vislist', 'base']."""
    words = []
    for part in re.split(r"[^A-Za-z0-9]+", name):
        words += [w.lower() for w in _SPLIT.findall(part)]
    return words


# Each group is one meaning; a query word in a group also finds the other words of the group.
SYNONYM_GROUPS = [
    "trim strip whitespace ltrim rtrim chomp",
    "fmt format snprintf sprintf printf vsnprintf strfmt fmtstr",
    "readfile slurp loadfile readall filebytes readtext loadtext fileread",
    "writefile writeall savefile writeatomic dumpfile",
    "sha256 sha1 hash digest checksum",
    "crc32 crc checksum",
    "png image",
    "inflate deflate zlib compress decompress gzip uncompress",
    "zip unzip archive extract",
    "read32 rd32 readu32 r32 rdu peek32 load32 rd16 rd8 rdf rdu8 rdu16 rd16s readfloat guestread peek",
    "write32 wr32 writeu32 poke wrf wr16 wr8 store32 guestwrite",
    "inram inrange bounds guestram validaddr ramsize",
    "lower tolower lowercase downcase lowers",
    "upper toupper uppercase",
    "endswith suffix hassuffix",
    "startswith prefix hasprefix",
    "split tokenize splitlines",
    "env getenv environment envflag envoff envon envint envstr flag switch setenv variable defaulton nonzero is1 flagexact equalsany intor stror",
    "now clock nowms nowns nowus nowseconds steady monotonic elapsed timer",
    "stamp timestamp filestamp datetime",
    "json escape jsonescape quote",
    "ini kv keyvalue cfg config",
    "parse parser decode read",
    "hex tohex hexstr hexdump",
    "sizetext humansize bytes humanize filesize",
    "pool cpool slot slotused slotaddr",
    "path filename basename extof extension dirname",
    "launch launchhidden hidden hiddengame harness boot spawn popen start codesign",
    "compiler compile build headless cxx",
    "shot screenshot capture",
    "player ped cj",
    "vehicle veh car",
    "camera cam view",
    "project worldtoscreen screen",
]
_SYN = {}
for _i, _g in enumerate(SYNONYM_GROUPS):
    for _w in _g.split():
        _SYN.setdefault(_w, set()).add(_i)


def synonyms(word):
    """Words that mean the same as `word` (including itself)."""
    w = word.lower()
    out = {w}
    for g in _SYN.get(w, ()):
        out.update(SYNONYM_GROUPS[g].split())
    return out


def tags_for(name, path, doc):
    words = split_name(name)
    tags = set(words)
    tags.add(name.lower().split("::")[-1])
    joined = "".join(words)
    tags.add(joined)
    # glued forms: rd32, read32, nowMs -> nowms
    for i in range(len(words) - 1):
        tags.add(words[i] + words[i + 1])
    exp = set()
    for t in tags:
        exp |= synonyms(t)
    return sorted(tags), sorted(exp - tags)


# ---- C / C++ scanner ------------------------------------------------------------------------------------------------
class _Scope:
    __slots__ = ("kind", "name", "anon", "func", "saved_head")

    def __init__(self, kind, name="", anon=False, func=None, saved_head=None):
        self.kind, self.name, self.anon, self.func, self.saved_head = kind, name, anon, func, saved_head


def _strip_prefix(head):
    """Drop `template <...>`, [[attributes]], __attribute__((...)) and storage words; -> (tokens, flags)."""
    out = []
    flags = set()
    i = 0
    n = len(head)
    while i < n:
        t = head[i]
        if t.s == "template" and i + 1 < n and head[i + 1].s == "<":
            depth = 0
            j = i + 1
            while j < n:
                if head[j].s == "<":
                    depth += 1
                elif head[j].s == ">":
                    depth -= 1
                elif head[j].s == ">>":
                    depth -= 2
                if depth <= 0:
                    break
                j += 1
            flags.add("template")
            i = j + 1
            continue
        if t.s == "[" and i + 1 < n and head[i + 1].s == "[":
            j = i + 2
            while j < n and not (head[j].s == "]" and j + 1 < n and head[j + 1].s == "]"):
                j += 1
            i = j + 2
            continue
        if t.s in ("__attribute__", "__declspec", "alignas") and i + 1 < n and head[i + 1].s == "(":
            depth = 0
            j = i + 1
            while j < n:
                if head[j].s == "(":
                    depth += 1
                elif head[j].s == ")":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            i = j + 1
            continue
        if t.s in ("static", "inline", "constexpr", "consteval", "extern", "virtual", "explicit", "friend",
                   "PS2_GUEST_CC", "__forceinline", "FORCE_INLINE", "SA_INLINE", "noinline"):
            flags.add(t.s)
            if t.s != "constexpr" or not out:
                i += 1
                continue
        out.append(t)
        i += 1
    return out, flags


def _find_call_paren(head):
    """Index of the '(' that opens a function's parameter list in `head`, or -1."""
    depth_angle = 0
    for i, t in enumerate(head):
        s = t.s
        if s == "<":
            depth_angle += 1
        elif s == ">" and depth_angle:
            depth_angle -= 1
        elif s == ">>" and depth_angle:
            depth_angle = max(0, depth_angle - 2)
        elif s == "=" and depth_angle == 0:
            # `operator=` is a name, anything else is an initializer
            if not (i and head[i - 1].s == "operator"):
                return -1
        elif s == "(":
            if i == 0:
                return -1
            prev = head[i - 1]
            if prev.k == "id" and prev.s not in CONTROL and (prev.s not in C_KEYWORDS or prev.s == "operator"):
                return i
            if i >= 2 and head[i - 2].s == "operator":  # operator() / operator== ...
                return i
            if prev.s == ")" and i >= 3 and head[i - 2].s == "(" and head[i - 3].s == "operator":
                return i
            return -1
    return -1


def _func_name(head, p):
    """Qualified name from the tokens before the '(' at p: A::B::~name / operator==."""
    j = p - 1
    parts = []
    # operator forms
    k = j
    while k >= 0 and k >= p - 4:
        if head[k].s == "operator":
            parts.append("operator" + "".join(t.s for t in head[k + 1:p]))
            j = k - 1
            break
        k -= 1
    else:
        parts.append(head[j].s)
        j -= 1
    if not parts:
        parts.append(head[j].s)
        j -= 1
    if j >= 0 and head[j].s == "~":
        parts[-1] = "~" + parts[-1]
        j -= 1
    while j >= 1 and head[j].s == "::" and head[j - 1].k == "id":
        parts.append(head[j - 1].s)
        j -= 2
    if j >= 0 and head[j].s == ">":  # Foo<T>::bar
        pass
    return "::".join(reversed(parts)), j


def _num_value(text, consts=None):
    """Integer value of a simple constant expression ('0x10u', '32u * 1024u', 'kGp + 0x6BC') or None."""
    t = text.strip()
    if not t or len(t) > 120:
        return None
    t = re.sub(r"\b(?:static_cast|uint32_t|int32_t|uint16_t|int16_t|uint8_t|int|unsigned)\b\s*(?=[(<])", "", t)
    t = re.sub(r"[<>](?=\()", "", t)
    t = re.sub(r"(0[xX][0-9a-fA-F']+|\d[\d']*)[uUlLzZ]+\b", r"\1", t).replace("'", "")
    try:
        node = ast.parse(t, mode="eval").body
    except SyntaxError:
        return None

    def ev(n):
        if isinstance(n, ast.Constant) and isinstance(n.value, int) and not isinstance(n.value, bool):
            return n.value
        if isinstance(n, ast.Name) and consts and n.id in consts and consts[n.id] is not None:
            return consts[n.id]
        if isinstance(n, ast.UnaryOp) and isinstance(n.op, (ast.USub, ast.Invert, ast.UAdd)):
            v = ev(n.operand)
            return None if v is None else (-v if isinstance(n.op, ast.USub) else (~v & 0xFFFFFFFF if isinstance(n.op, ast.Invert) else v))
        if isinstance(n, ast.BinOp):
            a, b = ev(n.left), ev(n.right)
            if a is None or b is None:
                return None
            ops = {ast.Add: lambda: a + b, ast.Sub: lambda: a - b, ast.Mult: lambda: a * b,
                   ast.LShift: lambda: a << b if 0 <= b < 64 else None, ast.RShift: lambda: a >> b if 0 <= b < 64 else None,
                   ast.BitOr: lambda: a | b, ast.BitAnd: lambda: a & b, ast.BitXor: lambda: a ^ b,
                   ast.FloorDiv: lambda: a // b if b else None, ast.Div: lambda: a // b if b else None}
            f = ops.get(type(n.op))
            return f() if f else None
        return None

    try:
        return ev(node)
    except Exception:
        return None


def _doc_above(lines, line_no, lang):
    """The comment block right above line `line_no` (1-based), joined, or ''."""
    out = []
    i = line_no - 2
    in_block = False
    while i >= 0:
        s = lines[i].strip()
        if lang == "c":
            if in_block:
                out.append(s.lstrip("/*").rstrip("*/").strip(" *"))
                if s.startswith("/*"):
                    in_block = False
                i -= 1
                continue
            if s.startswith("//"):
                out.append(s.lstrip("/").strip())
            elif s.endswith("*/"):
                if s.startswith("/*"):
                    out.append(s.strip("/*").strip(" *"))
                else:
                    in_block = True
                    out.append(s.rstrip("*/").strip(" *"))
            elif s.startswith("template") or s.startswith("[["):
                pass
            else:
                break
        else:
            if s.startswith("#") and not s.startswith("#!"):
                out.append(s.lstrip("#").strip())
            elif s.startswith("@"):
                pass
            else:
                break
        i -= 1
    text = " ".join(x for x in reversed(out) if x).strip()
    return re.sub(r"\s*[-=~*#]{4,}\s*", " ", text).strip()


def _trailing_comment(line):
    m = re.search(r"//\s?(.*)$", line)
    return m.group(1).strip() if m else ""


def _clean_sig(text):
    s = re.sub(r"\s+", " ", text).strip()
    s = re.sub(r"\s*([(),])\s*", lambda m: m.group(1) + (" " if m.group(1) == "," else ""), s)
    return s[:200]


def scan_c(text, path):
    """-> dict(funcs=[...], decls=[...], consts=[...], ntoks=array, nlines=array, lang='c')."""
    toks = tokenize(text, "c")
    lines = text.split("\n")
    is_header = path.endswith(HEADER_EXT)
    funcs, decls, consts = [], [], []
    stack = [_Scope("ns")]
    head = []
    stmt = []  # statement buffer inside bodies (constexpr locals)
    body_depth = 0
    cur_func = None
    body_norm = []
    paren = 0

    def ns_path():
        return "::".join(s.name for s in stack if s.kind in ("ns", "type") and s.name)

    def anon():
        return any(s.anon for s in stack)

    def add_const(seg_tokens, flags, scope_name, local):
        # seg_tokens: '[type...] name [[N]] = value...' ; returns the name
        eq = next((i for i, t in enumerate(seg_tokens) if t.s == "=" and t.k == "op"), -1)
        if eq <= 0:
            return
        j = eq - 1
        if seg_tokens[j].s == "]":
            while j > 0 and seg_tokens[j].s != "[":
                j -= 1
            j -= 1
        if j < 0 or seg_tokens[j].k != "id" or seg_tokens[j].s in C_KEYWORDS:
            return
        name_t = seg_tokens[j]
        vstart = seg_tokens[eq + 1].pos if eq + 1 < len(seg_tokens) else None
        if vstart is None:
            return
        vend = seg_tokens[-1].pos + len(seg_tokens[-1].s)
        vtext = text[vstart:vend]
        consts.append({"name": name_t.s, "line": name_t.line, "value_text": re.sub(r"\s+", " ", vtext)[:120],
                       "scope": scope_name, "local": local, "anon": anon() or "static" in flags,
                       "comment": _trailing_comment(lines[name_t.line - 1]) or _doc_above(lines, name_t.line, "c")[:200]})

    def const_stmt(tokens, local):
        t2, flags = _strip_prefix(tokens)
        if not tokens or ("constexpr" not in [t.s for t in tokens[:4]] and tokens[0].s != "const"
                          and not (len(tokens) > 1 and tokens[0].s == "static" and tokens[1].s == "const")):
            return
        if any(t.s == "(" for t in t2[:3]):
            return
        # split on commas at depth 0
        segs, cur, depth = [], [], 0
        for t in t2:
            if t.s in ("(", "{", "["):
                depth += 1
            elif t.s in (")", "}", "]"):
                depth -= 1
            if t.s == "," and depth == 0:
                segs.append(cur)
                cur = []
            else:
                cur.append(t)
        segs.append(cur)
        scope_name = cur_func["qual"] if local and cur_func else ns_path()
        for seg in segs:
            if seg:
                add_const(seg, flags, scope_name, local)

    def statement(h):
        if not h:
            return
        if h[0].s in ("using", "typedef", "return", "friend", "goto", "static_assert", "namespace", "template") and \
                not (h[0].s == "template" and len(h) > 1):
            return
        const_stmt(h, False)
        if is_header or True:
            h2, flags = _strip_prefix(h)
            if not h2 or h2[0].s in ("using", "typedef", "return", "friend", "case", "default", "public", "private",
                                     "protected", "class", "struct", "enum", "union"):
                return
            p = _find_call_paren(h2)
            if p > 0:
                # a declaration needs a type before the name (or a ctor / dtor in a class)
                name, j = _func_name(h2, p)
                if j < 0 and stack[-1].kind != "type":
                    return  # a macro call like FOO(x);
                if name.split("::")[-1] in C_KEYWORDS:
                    return
                if not is_header:
                    return  # declarations in .cpp files are forward declarations: not interesting
                start = h2[0].pos
                decls.append({"name": name.split("::")[-1], "qual": _qual(ns_path(), name), "line": h2[p - 1].line,
                              "sig": _clean_sig(text[start:h[-1].pos + len(h[-1].s)]), "anon": anon() or "static" in flags,
                              "kind": "decl", "doc": _doc_above(lines, h[0].line, "c") or _trailing_comment(lines[h[-1].line - 1])})

    def classify(h):
        h2, flags = _strip_prefix(h)
        if not h2:
            return _Scope("block")
        ids = [t.s for t in h2]
        if "namespace" in ids[:2]:
            k = ids.index("namespace")
            nm = h2[k + 1].s if k + 1 < len(h2) and h2[k + 1].k == "id" else ""
            nm = "::".join(t.s for t in h2[k + 1:] if t.k == "id")
            return _Scope("ns", nm, anon=not nm)
        if ids[0] == "extern" or (h2[0].k == "str" and len(h2) == 1):
            return _Scope("ns")
        if len(h) >= 2 and h[0].s == "extern" and h[1].k == "str":
            return _Scope("ns")
        first = ids[0] if ids[0] != "typedef" else (ids[1] if len(ids) > 1 else "")
        if first in ("class", "struct", "union", "enum") and "(" not in ids:
            nm = ""
            for t in h2[1:]:
                if t.s in (":", "final"):
                    break
                if t.k == "id" and t.s not in ("class", "struct", "alignas", "final"):
                    nm = t.s
            return _Scope("type" if first != "enum" else "enum", nm)
        p = _find_call_paren(h2)
        if p > 0:
            # constructor initializer list with a brace member init: `: a(x), b{y}` -> this '{' is not the body
            depth = 0
            close = -1
            for i in range(p, len(h2)):
                if h2[i].s == "(":
                    depth += 1
                elif h2[i].s == ")":
                    depth -= 1
                    if depth == 0:
                        close = i
                        break
            tail = h2[close + 1:] if close >= 0 else []
            if tail and any(t.s == ":" for t in tail) and h2[-1].k == "id":
                return _Scope("initbrace", saved_head=h)
            name, j = _func_name(h2, p)
            if name.split("::")[-1] in C_KEYWORDS:
                return _Scope("block")
            if j < 0 and stack[-1].kind != "type" and "::" not in name:
                # no return type: a macro-made block like TEST(x) { } or a ctor in a class; still index it
                pass
            start = h[0].pos
            sig_end = h[-1].pos + len(h[-1].s)
            ret = text[h2[0].pos:h2[max(0, j)].pos + len(h2[max(0, j)].s)] if j >= 0 else ""
            f = {"name": name.split("::")[-1], "qual": _qual(ns_path(), name), "line": h2[p - 1].line,
                 "head_line": h[0].line, "sig": _clean_sig(text[start:sig_end]), "ret": _clean_sig(ret),
                 "anon": anon() or "static" in flags, "static": "static" in flags, "inline": "inline" in flags,
                 "template": "template" in flags, "kind": "method" if (stack[-1].kind == "type" or "::" in name) else "function",
                 "doc": _doc_above(lines, h[0].line, "c")}
            return _Scope("func", name, func=f)
        if any(t.s == "=" for t in h2):
            return _Scope("init")
        return _Scope("block")

    for t in toks:
        s = t.s
        if t.k == "pp":
            m = re.match(r"#\s*define\s+([A-Za-z_]\w*)(?!\()\s+(.+)", t.s.replace("\\\n", " "))
            if m and cur_func is None:
                v = re.sub(r"//.*$|/\*.*?\*/", "", m.group(2)).strip()
                consts.append({"name": m.group(1), "line": t.line, "value_text": v[:120], "scope": "#define",
                               "local": False, "anon": False, "comment": _trailing_comment(t.s) or _doc_above(lines, t.line, "c")[:200]})
            continue
        if cur_func is not None:
            body_norm.append(norm_token(t, "c"))
            if s == "{":
                body_depth += 1
                stmt = []
            elif s == "}":
                body_depth -= 1
                stmt = []
                if body_depth == 0:
                    cur_func["end"] = t.line
                    body_norm.pop()
                    cur_func["ntok"] = len(body_norm)
                    cur_func["body_hash"] = "%08x" % zlib.crc32("\x00".join(body_norm).encode())
                    cur_func["calls_getenv"] = cur_func.get("calls_getenv", False)
                    funcs.append(cur_func)
                    cur_func = None
                    body_norm = []
                    stack.pop()
                    head = []
            elif s == ";":
                if stmt:
                    const_stmt(stmt, True)
                stmt = []
            else:
                stmt.append(t)
                if s == "getenv" or s == "SDL_getenv":
                    cur_func["calls_getenv"] = True
            continue
        top = stack[-1]
        if top.kind in ("init", "block", "enum", "initbrace") and top.kind != "type":
            if s == "{":
                stack.append(_Scope("block" if top.kind != "init" else "init"))
                if top.kind == "block" and stack[-2].kind == "block":
                    pass
            elif s == "}":
                popped = stack.pop()
                if popped.kind == "initbrace":
                    head = list(popped.saved_head) + [Tok("op", "{}", t.line, t.pos)]
                else:
                    head = []
            continue
        if s == "(":
            paren += 1
            head.append(t)
        elif s == ")":
            paren = max(0, paren - 1)
            head.append(t)
        elif s == ";" and paren == 0:
            statement(head)
            head = []
        elif s == "{":
            sc = classify(head)
            if sc.kind == "func":
                cur_func = sc.func
                body_depth = 1
                body_norm = []
                stmt = []
            stack.append(sc)
            if sc.kind != "initbrace":
                head = []
            paren = 0
        elif s == "}":
            if len(stack) > 1:
                stack.pop()
            head = []
            paren = 0
        elif s in ("public", "private", "protected", "signals", "slots") and top.kind == "type" and not head:
            head = [t]
        elif s == ":" and len(head) == 1 and head[0].s in ("public", "private", "protected", "signals", "slots"):
            head = []
        else:
            head.append(t)
    if cur_func is not None:  # unbalanced file: keep what we have
        cur_func["end"] = toks[-1].line if toks else cur_func["line"]
        cur_func["ntok"] = len(body_norm)
        cur_func["body_hash"] = "%08x" % zlib.crc32("\x00".join(body_norm).encode())
        funcs.append(cur_func)
    # resolve constant values inside the file (kGp + 0x6BC)
    known = {}
    for c in consts:
        c["value"] = _num_value(c["value_text"], known)
        known.setdefault(c["name"], c["value"])
    ntoks = array.array("I", (token_code(norm_token(t, "c")) for t in toks))
    nlines = array.array("I", (t.line for t in toks))
    return {"lang": "c", "funcs": funcs, "decls": decls, "consts": consts, "ntoks": ntoks, "nlines": nlines,
            "nline_count": len(lines), "addrlits": address_literals(toks)}


def _int_lit(s):
    t = s.replace("'", "").rstrip("uUlLzZ")
    try:
        return int(t, 0) if t[:2].lower() in ("0x", "0b") or t == "0" or not t.startswith("0") else int(t, 8)
    except ValueError:
        return None


ADDR_LO, ADDR_HI = 0x00100000, 0x02000000


def address_literals(toks):
    """Game-address-like literals for the address lint: [(key, line)].
    key: '0x00XXXXXX' (a hex literal of 6+ digits in the guest range), 'ram32' (32 MB written as the RAM size:
    0x02000000 / 0x01FFFFFF / 32 * 1024 * 1024)."""
    out = []
    n = len(toks)
    for i, t in enumerate(toks):
        if t.k != "num":
            continue
        s = t.s
        if s[:2].lower() == "0x":
            v = _int_lit(s)
            if v is None:
                continue
            digits = len(s[2:].replace("'", "").rstrip("uUlLzZ"))
            if v in (0x02000000, 0x01FFFFFF):
                out.append(("ram32", t.line))
            elif ADDR_LO <= v < ADDR_HI and digits >= 6:
                out.append(("0x%08X" % v, t.line))
        elif s.rstrip("uUlL") == "32" and i + 4 < n and toks[i + 1].s == "*" and toks[i + 2].s.rstrip("uUlL") == "1024" \
                and toks[i + 3].s == "*" and toks[i + 4].s.rstrip("uUlL") == "1024":
            out.append(("ram32", t.line))
    return out


def _qual(ns, name):
    return (ns + "::" + name) if ns else name


# ---- Python scanner -------------------------------------------------------------------------------------------------
def scan_py(text, path):
    toks = tokenize(text, "py")
    lines = text.split("\n")
    funcs, consts = [], []
    try:
        tree = ast.parse(text)
    except (SyntaxError, ValueError):
        tree = None
    # line -> normalized tokens (for body hashes)
    by_line = {}
    for t in toks:
        by_line.setdefault(t.line, []).append(norm_token(t, "py"))

    def walk(body, prefix, cls):
        for node in body:
            if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
                end = getattr(node, "end_lineno", node.lineno)
                try:
                    args = ast.unparse(node.args)
                except Exception:
                    args = "..."
                doc = ast.get_docstring(node) or _doc_above(lines, node.lineno, "py")
                body_start = node.body[0].lineno if node.body else node.lineno
                norm = []
                for ln in range(body_start, end + 1):
                    norm += by_line.get(ln, [])
                funcs.append({"name": node.name, "qual": prefix + node.name, "line": node.lineno, "end": end,
                              "head_line": node.lineno, "sig": "def %s(%s)" % (node.name, args),
                              "ret": "", "anon": node.name.startswith("_"), "static": False, "inline": False,
                              "template": False, "kind": "method" if cls else "function", "doc": (doc or "").strip(),
                              "ntok": len(norm), "body_hash": "%08x" % zlib.crc32("\x00".join(norm).encode()),
                              "calls_getenv": "environ" in text[_line_off(lines, node.lineno):_line_off(lines, end + 1)]})
            elif isinstance(node, ast.ClassDef):
                walk(node.body, prefix + node.name + ".", True)
            elif isinstance(node, ast.Assign) and not cls and prefix == "":
                for tg in node.targets:
                    if isinstance(tg, ast.Name) and re.fullmatch(r"[A-Z][A-Z0-9_]+", tg.id):
                        seg = ast.get_source_segment(text, node.value) or ""
                        val = node.value.value if isinstance(node.value, ast.Constant) and isinstance(node.value.value, int) \
                            and not isinstance(node.value.value, bool) else None
                        consts.append({"name": tg.id, "line": node.lineno, "value_text": re.sub(r"\s+", " ", seg)[:120],
                                       "value": val, "scope": "", "local": False, "anon": tg.id.startswith("_"),
                                       "comment": _trailing_comment(lines[node.lineno - 1].replace("#", "//", 1))
                                       if "#" in lines[node.lineno - 1] else _doc_above(lines, node.lineno, "py")[:200]})

    if tree is not None:
        walk(tree.body, "", False)
    ntoks = array.array("I", (token_code(norm_token(t, "py")) for t in toks))
    nlines = array.array("I", (t.line for t in toks))
    return {"lang": "py", "funcs": funcs, "decls": [], "consts": consts, "ntoks": ntoks, "nlines": nlines,
            "nline_count": len(lines)}


def _line_off(lines, ln):
    return sum(len(x) + 1 for x in lines[:max(0, ln - 1)])


def text_or_empty(path):
    """The file's text (UTF-8, bad bytes replaced); "" when it cannot be read. check_duplicates.py and guestdb.py read
    source files with it."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def scan_file(path, rel):
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    if rel.endswith(PY_EXT):
        return scan_py(text, rel)
    return scan_c(text, rel)


# ---- file list + cache ----------------------------------------------------------------------------------------------
def owner_of(rel):
    """Whose file it is: a key of GAMES ("stories": both cities use it), or "" for shared code."""
    p = rel.split("/")
    if p[0] == GAMES_DIR and len(p) > 2:
        return p[2] if p[1] == "stories" and p[2] in ("vcs", "lcs") else p[1]
    if rel.startswith(SA_PLACES):
        return "sa"
    if p[0] in ("tools", "tests") and len(p) > 1 and p[1].split("_")[0] in ("bully", "stories"):
        return p[1].split("_")[0]
    return ""


def in_game(rel, game):
    """Is the file the game's own, or shared by both Stories cities when `game` is one of them? "stories" takes both cities."""
    own = owner_of(rel)
    return own == game or (game in ("vcs", "lcs") and own == "stories") or (game == "stories" and own in ("vcs", "lcs"))


def in_scope(rel):
    if not rel.endswith(C_EXT + PY_EXT):
        return False
    top = rel.split("/")[0]
    if top not in SCOPE_DIRS:
        return False
    r = "/" + rel
    return not any(p in r for p in EXCLUDE_PARTS)


def list_under(root, dirs):
    """Tracked + untracked (not ignored) files under `dirs`, relative, '/'-separated."""
    try:
        out = subprocess.run(["git", "-C", root, "ls-files", "-co", "--exclude-standard", "--"] + list(dirs),
                             capture_output=True, text=True, timeout=30).stdout.split("\n")
        files = [f for f in out if f]
    except Exception:
        files = []
    if not files:  # not a git checkout (tests use plain folders)
        for d in dirs:
            for dp, dn, fn in os.walk(os.path.join(root, d)):
                dn[:] = [x for x in dn if x not in ("build", ".git", "__pycache__") and not x.startswith("generated")]
                files += [os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/") for f in fn]
    return sorted(f for f in set(files) if os.path.isfile(os.path.join(root, f)))


def list_files(root=ROOT):
    """The files in scope of load()."""
    return [f for f in list_under(root, SCOPE_DIRS) if in_scope(f)]


def game_files(root=ROOT):
    """The code files under games/. A game that joined with its own copy of the shared code (games/stories/src/X next to src/X) is
    listed without those copies: the shared original is the one to find."""
    out = []
    for rel in list_under(root, [GAMES_DIR]):
        if not rel.endswith(C_EXT + PY_EXT) or any(p in "/" + rel for p in EXCLUDE_PARTS):
            continue
        inner = rel.split("/", 2)[-1]
        if inner.split("/")[0] in SCOPE_DIRS and os.path.isfile(os.path.join(root, inner)):
            continue
        out.append(rel)
    return out


def _cache_tag():
    """The cache is valid for this exact indexer source (a scanner fix re-scans every file)."""
    with open(os.path.abspath(__file__), "rb") as f:
        return "%d-%08x" % (CACHE_VERSION, zlib.crc32(f.read()))


def default_cache(root=ROOT):
    return os.path.join(root, "build", "cache", "codeindex.pickle")


def load(root=ROOT, cache=True, files=None, rebuild=False):
    """-> {rel: scan dict} for every file in scope. cache: True (default path), a path, or False."""
    cpath = default_cache(root) if cache is True else cache
    old = {}
    if cpath and not rebuild and os.path.exists(cpath):
        try:
            with open(cpath, "rb") as f:
                blob = pickle.load(f)
            if blob.get("version") == _cache_tag():
                old = blob["files"]
        except Exception:
            old = {}
    files = list_files(root) if files is None else files
    out = {}
    changed = False
    for rel in files:
        p = os.path.join(root, rel)
        try:
            st = os.stat(p)
        except OSError:
            continue
        key = (st.st_mtime_ns, st.st_size)
        e = old.get(rel)
        if e and e[0] == key:
            out[rel] = e[1]
            continue
        try:
            out[rel] = scan_file(p, rel)
        except Exception as ex:  # never let one odd file stop the index
            out[rel] = {"lang": "py" if rel.endswith(".py") else "c", "funcs": [], "decls": [], "consts": [],
                        "ntoks": array.array("I"), "nlines": array.array("I"), "nline_count": 0, "error": str(ex)}
        old[rel] = (key, out[rel])
        changed = True
    if cpath and (changed or set(old) != set(out)):
        try:
            os.makedirs(os.path.dirname(cpath), exist_ok=True)
            tmp = cpath + ".tmp%d" % os.getpid()
            with open(tmp, "wb") as f:
                pickle.dump({"version": _cache_tag(), "files": {k: old[k] for k in out}}, f, protocol=pickle.HIGHEST_PROTOCOL)
            os.replace(tmp, cpath)
        except OSError:
            pass
    return out


def load_with_games(root=ROOT, cache=True, rebuild=False, game=None):
    """load() plus the games' folders (game_files). game: only that game's files and the shared ones."""
    out = dict(load(root, cache=cache, rebuild=rebuild))
    own = os.path.join(root, "build", "cache", "codeindex_all_games.pickle") if cache else False
    out.update(load(root, cache=own, files=game_files(root), rebuild=rebuild))
    return {r: d for r, d in out.items() if not owner_of(r) or in_game(r, game)} if game else out


def entries(index):
    """Flat list of searchable entries: functions, header declarations and constants (dicts with 'file' and 'kind')."""
    out = []
    for rel, d in index.items():
        for f in d["funcs"]:
            e = dict(f)
            e["file"] = rel
            out.append(e)
        for f in d["decls"]:
            e = dict(f)
            e["file"] = rel
            out.append(e)
        for c in d["consts"]:
            if c.get("local") and c.get("value") is None:
                continue
            e = {"name": c["name"], "qual": (c["scope"] + "::" + c["name"]) if c["scope"] and c["scope"] != "#define" else c["name"],
                 "line": c["line"], "kind": "define" if c["scope"] == "#define" else "const",
                 "sig": "%s = %s" % (c["name"], c["value_text"]), "doc": c.get("comment", ""), "anon": c.get("anon", False),
                 "value": c.get("value"), "file": rel, "local": c.get("local", False)}
            out.append(e)
    return out


def is_shared_home(rel):
    """A file meant to be included / imported by others (a header outside a feature folder, or a tools/ module)."""
    if rel.startswith("src/util/") or rel.startswith("launcher/core/"):
        return True
    if rel.endswith(HEADER_EXT) and not rel.startswith("tests/"):
        return True
    return rel.startswith("tools/") and rel.endswith(".py") and rel.count("/") == 1 and \
        os.path.basename(rel) in SHARED_PY


# Where a helper of this kind belongs (docs/HELPERS.md). A home marked planned may not exist yet: create it (new file,
# header-only standard C++) rather than adding one more file-local copy.
HOMES = [
    # (home, what, helper names)
    ("src/util/str.h", "strings (namespace sa_util): lower (std::tolower) / lowerAscii / upper / trim / trimBlank / trimEnds / startsWith / endsWith / contains / appendUtf8 / join / leafName / trimChars / splitVerb / splitParts / isOneOf",
     "lower upper trim ltrim rtrim split startsWith endsWith hex fmt strfmt lowerS upperS sizeText extOf fileName lowerAscii "
     "trimmed appendUtf8 join joinTabs rejoin leafName leafOf trimChars trimSet splitVerb splitCommand verbRest "
     "contains"),
    ("src/util/env.h", "environment switches, THE parser (namespace sa_env): defaultOn / off ('0' = off), nonZero, is1, flag(name, def), flagExact, opt, equalsAny, inList, isSet, intOr / intClamped / int64Or / ulongOr, strOr / nonEmpty",
     "envOff envOn envFlag envInt envStr envBool envDefaultOn envNumber envPercent envMb envOr envOffDraw defaultOn nonZero is1 flagExact optExact equalsAny inList isSet isNonEmpty intOr intClamped int64Or ulongOr strOr nonEmpty rawValue firstNonEmpty"),
    ("src/util/clock.h", "monotonic clock (one epoch) and file-name stamps",
     "nowNs nowMs nowUs nowSeconds stamp fileStamp localStamp utcStamp"),
    ("src/util/file_io.h", "whole-file reads and writes (namespace sa_util): readFile (text or bool + out), readBytes (byte vector), readTail, writeFile (bytes / string / vector, parent folders made), writeFileAtomic, uniqueDir (root / name, else name-2 ...)",
     "readFile readAll slurp fileBytes readBytes writeFile writeText writeBytes spit writeAtomic readTail"),
    ("tests/test_files.h", "scratch files for the headless C++ checks: sa_test::writeFile (= sa_util::writeFile)", ""),
    ("src/util/bytes.h","little / big endian integers in a byte buffer (le16 / le32 / be32 / putLe16 / putLe32 / putLe64 / putLeF32 / putBe32; not guest RAM)",
     "le16 le32 be32 be16 get32 put16 put32 put64 putf putLe16 putLe32 putLe64 putLeF32 putBe32"),
    ("src/util/sha1.h", "SHA-1, streaming class Sha1 + sha1Hex (next to src/util/sha256.h)", "sha1 sha1Hex Sha1"),
    ("src/util/sa_home.h", "the data home (sa_home): default folder, marker, resolve() of the game / saves / mods paths (tools/sa_paths.py in Python)",
     "defaultHome gameHome resolveHome dataHome"),
    ("src/util/crc32.h", "CRC-32 (0xEDB88320), continuable", "crc32 crc32Of pngCrc32"),
    ("src/util/sha256.h", "SHA-256, streaming class Sha256 + sha256Hex (next to src/util/sha1.h)", "sha256 sha256Hex Sha256 fileSha256"),
    ("src/util/png.h", "PNG pieces: pngUnfilterRow (the decoders keep their limits), pngChunk (the writers)", "pngUnfilterRow pngChunk chunk unfilter decodePng readPng writePng encodePng"),
    ("src/util/zip.h", "zip central directory: findEnd / readDirEntry / dataStart (sa_util::zip)",
     "findEnd readDirEntry readDirectory dataStart dirReadText zip readZip zipEntries centralDirectory eocd"),
    ("src/util/atomic_util.h", "atomic counters: atomicMax (peak), storeZero (reset a list of counters)", "atomicMax storeZero resetCounters"),
    ("src/util/zlib_util.h", "zlib inflate with a size limit: sa_util::zlibInflate (targets that link zlib)", "inflate inflateStream inflateZlib zlibInflate deflateZlib"),
    ("src/util/vec3.h", "3D float points: dist3 / dist3Sq (distance between two float[3])", "dist3 dist3Sq distance dist distSq vecDist"),
    ("src/util/kv.h", "key=value / ini text: truthy / falsy / iniSections / splitLine", "iniValue truthy falsy parseKv iniSections splitLine splitKv"),
    ("src/util/json_out.h", "JSON writer / string escape", "jsonEscape escapeJson"),
    # cleanup4 (debug / input group) homes
    ("src/util/strfmt.h", "printf into a std::string: sa_str::fmt<Cap> (Cap = the old char buffer; longer text is cut)",
     "fmt strfmt vfmt"),
    ("src/util/u8path.h", "std::filesystem::path <-> UTF-8 std::string: sa_util::u8 / pathOf", "u8 pathOf fromU8 u8path"),
    ("src/util/settings_rows.h", "settings registration: settings::Rows (page / section once; toggle / choice / menuKey / spec)",
     "settingsRows Rows addToggle addChoice"),
    ("src/core/guest/hook.h", "replace a guest function with a host hook (lookup + replace + 'cannot hook' line)",
     "hook hookGuest replaceGuest"),
    ("src/game/sa_guest.h", "guest RAM view (PS2_RAM_SIZE), rd/wr accessors, CPool walking",
     "inRam rd32 rd16 rd16s rd8 rdf rdu wr32 wrf wr16 wr8 r32 rdF ram guestRam slotUsed slotAddr poolOf pedPool"),
    ("src/core/guest/hook.h", "hook a game function (replaceFunction, keep the original, report a failure)", "replace hookFunction hookGame replaceHook"),
    ("src/game/sa_addr.h", "game addresses + struct offsets (SLUS_209.46); relocated tables only via sa_wideids.h", ""),
    ("src/game/sa_wideids.h", "relocated / widened tables (model infos, streaming, render lists ...)", ""),
    ("src/game/sa_keygen.h", "the game's name keys (CKeyGen::GetUppercaseKey: model info +4)", "modelKey uppercaseKey keyOfName"),
    ("src/game/sa_modscript.h", "what the CLEO and Lua script hosts share: answer-once replies, keys the game may read", "once keysForGame"),
    ("src/core/vu1/vu1_window.h", "VU1 world / vehicle / ped setup: VU data rows, window-matrix fold, strip det / ADC bridging, VcsWorld constants",
     "vuRow foldWindow windowFromData homXYW stripDet det3d bridgeStrip transientStrip windowTex colourScaled colourFinal clipRowsZW primOf helperProgram"),
    ("src/util/picture_view.h", "a camera view, world-to-screen projection, the game frames around the picture on screen and their blend", "worldToScreen project toCamera bracket"),
    ("src/ui/key_repeat.h", "the overlay menus' key tracker: ui::KeyRepeat (now / prev, edge, auto-repeat after 0.38 s every 60 ms)",
     "KeyRepeat keyRepeat autoRepeat"),
    ("src/game/sa_model_origin.h", "where a model comes from for the overlays: modelorigin::originOf(kind, model, imgToo) (name + disc / mod source, 2 s cache)",
     "originOf modelOrigin modelSource sourceOf"),
    ("tools/gamectl.py", "THE hidden-run harness (HiddenGame for SA or Bully: scratch copy, env, start, boot, quit) + control-channel commands",
     "HiddenGame add_hidden_args split_argv numbers reply_fields Checks skip_intro wait_player boot perf launch_hidden "
     "wait_ready send available cmd shot tap frames"),
    ("tools/headless.py", "build and run a headless C++ test (compiler search, incremental build, a check's main)",
     "compiler build_test run_check run_cpp_test"),
    ("tools/sa_paths.py", "repository / game paths (ROOT)", ""),
    ("tools/filehash.py", "hex digest of a file read in blocks (sha256 default, any hashlib name)",
     "file_hash sha256_of sha256_file file_sha256 sha1_file digest_file"),
    ("tools/pngio.py", "PNG in Python without Pillow: chunks, unfilter_row (the row filters), encode (8-bit RGB / RGBA), png_chunk",
     "chunks unfilter_row unfilter paeth encode write_png png_chunk"),
    ("tools/elfio.py", "ELF32 readers for the game's ELF: PT_LOAD segments, section headers",
     "elf_segments elf_sections load_elf"),
    ("tools/progress.py", "the launcher's @sa progress lines (event / stage / die) and --game -> SA_TOOLS_GAME",
     "event stage die json_progress game_from_argv apply_game_arg progress_event"),
]
HELPER_HOME = {}
for _home, _what, _names in HOMES:
    for _n in _names.split():
        HELPER_HOME[_n] = _home


SHARED_PY = {"gamectl.py", "sa_paths.py", "toolchain.py", "build_dir.py", "codeindex.py", "guestdb.py", "slots.py",
             "app_ids.py", "sa_disc.py", "chd.py", "headless.py", "android_env.py", "deps.py", "progress.py", "pngio.py", "filehash.py", "elfio.py"}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rebuild", action="store_true", help="ignore the cache")
    ap.add_argument("--stats", action="store_true")
    a = ap.parse_args()
    import time
    t0 = time.time()
    idx = load(rebuild=a.rebuild)
    nf = sum(len(d["funcs"]) for d in idx.values())
    nd = sum(len(d["decls"]) for d in idx.values())
    nc = sum(len(d["consts"]) for d in idx.values())
    nt = sum(len(d["ntoks"]) for d in idx.values())
    errs = [r for r, d in idx.items() if d.get("error")]
    print("indexed %d files: %d functions, %d declarations, %d constants, %d tokens in %.1f s (cache %s)" %
          (len(idx), nf, nd, nc, nt, time.time() - t0, default_cache()))
    for r in errs:
        print("  not parsed: %s: %s" % (r, idx[r]["error"]))


if __name__ == "__main__":
    main()
