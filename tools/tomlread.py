"""Reads the TOML this project's tools write and read (the analyzer's output, game/<game>/overrides.toml, Ghidra's
export), with the standard library of Python 3.8: tomllib only exists from 3.11, and macOS' own python3 is 3.9.

    import tomlread
    config = tomlread.load(path)

Covers: comments, [table] and [[array of tables]], bare / quoted / dotted keys, one-line "basic" and 'literal' strings,
integers (also 0x / 0o / 0b), floats, true / false, arrays over several lines and inline tables. No multi-line strings
and no dates: those raise ValueError, as any malformed text does.
"""
import re

_SPACE = re.compile(r"[ \t]*")
_BLANK = re.compile(r"(?:[ \t\r\n]+|#[^\n]*)*")  # also over line ends and comments
_BARE_KEY = re.compile(r"[A-Za-z0-9_-]+")
_BASIC = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
_LITERAL = re.compile(r"'([^'\n]*)'")
_WORD = re.compile(r"[^ \t\r\n,\]\}#]+")
_ESCAPE = re.compile(r"\\(u[0-9a-fA-F]{4}|U[0-9a-fA-F]{8}|.)")
_ESCAPES = {"b": "\b", "t": "\t", "n": "\n", "f": "\f", "r": "\r", '"': '"', "\\": "\\"}


class _Reader:
    def __init__(self, text):
        self.text, self.pos = text, 0

    def error(self, what):
        raise ValueError("TOML line %d: %s" % (self.text.count("\n", 0, self.pos) + 1, what))

    def match(self, pattern):
        m = pattern.match(self.text, self.pos)
        if m:
            self.pos = m.end()
        return m

    def take(self, s):
        if self.text.startswith(s, self.pos):
            self.pos += len(s)
            return True
        return False

    def expect(self, s):
        if not self.take(s):
            self.error("expected %r" % s)

    def string(self):
        if self.text.startswith(('"""', "'''"), self.pos):
            self.error("multi-line strings are not supported")
        m = self.match(_LITERAL)
        if m:
            return m.group(1)
        m = self.match(_BASIC)
        if not m:
            self.error("unterminated string")

        def unescape(e):
            c = e.group(1)
            if len(c) > 1:
                return chr(int(c[1:], 16))
            if c not in _ESCAPES:
                self.error("unknown escape \\" + c)
            return _ESCAPES[c]

        return _ESCAPE.sub(unescape, m.group(1))

    def key(self):
        parts = []
        while True:
            self.match(_SPACE)
            if self.text.startswith(('"', "'"), self.pos):
                parts.append(self.string())
            else:
                m = self.match(_BARE_KEY)
                if not m:
                    self.error("expected a key")
                parts.append(m.group(0))
            self.match(_SPACE)
            if not self.take("."):
                return parts

    def value(self):
        if self.text.startswith(('"', "'"), self.pos):
            return self.string()
        if self.take("["):
            out = []
            while True:
                self.match(_BLANK)
                if self.take("]"):
                    return out
                out.append(self.value())
                self.match(_BLANK)
                if not self.take(","):
                    self.expect("]")
                    return out
        if self.take("{"):
            table = {}
            self.match(_SPACE)
            if self.take("}"):
                return table
            while True:
                self.pair(table)
                self.match(_SPACE)
                if not self.take(","):
                    self.expect("}")
                    return table
        m = self.match(_WORD)
        word = m.group(0) if m else ""
        if word in ("true", "false"):
            return word == "true"
        try:
            return int(word.replace("_", ""), 0)
        except ValueError:
            pass
        try:
            return float(word.replace("_", ""))
        except ValueError:
            self.error("not a value this reader knows: %r" % word)

    def table(self, root, parts):
        """The table `parts` names below `root` (made as needed; an array of tables means its last one)."""
        for p in parts:
            root = root.setdefault(p, {})
            if isinstance(root, list) and root:
                root = root[-1]
            if not isinstance(root, dict):
                self.error("%r is not a table" % p)
        return root

    def pair(self, into):
        parts = self.key()
        self.expect("=")
        self.match(_SPACE)
        table = self.table(into, parts[:-1])
        if parts[-1] in table:
            self.error("%r is set twice" % parts[-1])
        table[parts[-1]] = self.value()


def loads(text):
    r = _Reader(text)
    root = current = {}
    while True:
        r.match(_BLANK)
        if r.pos >= len(r.text):
            return root
        if r.take("[["):
            parts = r.key()
            r.expect("]]")
            tables = r.table(root, parts[:-1]).setdefault(parts[-1], [])
            if not isinstance(tables, list):
                r.error("%r is not an array of tables" % parts[-1])
            current = {}
            tables.append(current)
        elif r.take("["):
            parts = r.key()
            r.expect("]")
            current = r.table(root, parts)
        else:
            r.pair(current)
        r.match(_SPACE)
        if r.pos < len(r.text) and r.text[r.pos] not in "#\r\n":
            r.error("text after the value")


def load(path):
    with open(path, "rb") as f:
        return loads(f.read().decode("utf-8-sig"))
