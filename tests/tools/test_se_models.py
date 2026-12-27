"""games/bully/tools/se_models.py: the PC's model numbers in made-up Lua 5.0 scripts become the disc's, wherever the number travels."""
import os
import struct
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "games", "bully", "tools"))
import se_fixes  # noqa: E402
import se_import  # noqa: E402
import se_models  # noqa: E402

MOVE, LOADK, GETUPVAL, GETGLOBAL, NEWTABLE, JMP, EQ, CALL, RETURN, SETLIST, CLOSURE = 0, 1, 4, 5, 10, 20, 21, 25, 27, 31, 34


def abc(op, a=0, b=0, c=0):
    return op | c << 6 | b << 15 | a << 24


def abx(op, a, bx):
    return op | bx << 6 | a << 24


def jump(n):
    return abx(JMP, 0, n + 131071)


def text(s):
    return struct.pack("<I", len(s) + 1) + s.encode() + b"\0"


def function(constants, code, kids=(), upvalues=0):
    out = struct.pack("<II4B", 0, 0, upvalues, 0, 0, 10) + struct.pack("<III", 0, 0, 0) + struct.pack("<I", len(constants))
    for k in constants:
        out += b"\4" + text(k) if isinstance(k, str) else b"\3" + struct.pack("<f", k)
    return out + struct.pack("<I", len(kids)) + b"".join(kids) + struct.pack("<I%dI" % len(code), len(code), *code)


def lua_chunk(main):
    return b"\x1bLuaP" + bytes([1, 4, 4, 4, 6, 8, 9, 9, 4]) + b"\0" * 4 + main


def chunk_numbers(raw):
    return [k[1] for constants, _ in se_models.parse(raw) for k in constants if k[0] == "n"]


def names_file(models):
    """a default.idb: a number, the model's name, its pictures' name, each text padded to four bytes"""
    pad = lambda s: s.encode() + b"\0" * (4 - len(s) % 4)  # noqa: E731
    return b"\0" * 12 + b"".join(struct.pack("<I", n) + pad(name) + pad(name) for name, n in models) + b"\0" * 16


def call(name, number):
    return function([name, number], [abx(GETGLOBAL, 0, 0), abx(LOADK, 1, 1), abc(CALL, 0, 2, 1), abc(RETURN, 0, 1)])


def captured(number):
    """local santa = number; function: LoadPedModels({santa}) PedCreatePoint(santa)"""
    inner = function(["LoadPedModels", "PedCreatePoint"],
                     [abx(GETGLOBAL, 0, 0), abc(NEWTABLE, 1), abc(GETUPVAL, 2, 0), abx(SETLIST, 1, 0), abc(CALL, 0, 2, 1),
                      abx(GETGLOBAL, 0, 1), abc(GETUPVAL, 1, 0), abc(CALL, 0, 2, 1), abc(RETURN, 0, 1)], upvalues=1)
    return lua_chunk(function([number], [abx(LOADK, 0, 0), abx(CLOSURE, 1, 0), abc(MOVE, 0, 0), abc(RETURN, 0, 1)], [inner]))


def branches(one, other):
    """if .. then item = one else item = other end GiveAmmoToPlayer(item)"""
    return lua_chunk(function([one, other, "GiveAmmoToPlayer"],
                          [abc(EQ, 0, 3, 4), jump(2), abx(LOADK, 0, 0), jump(1), abx(LOADK, 0, 1),
                           abx(GETGLOBAL, 1, 2), abc(MOVE, 2, 0), abc(CALL, 1, 2, 1), abc(RETURN, 0, 1)]))


class SeModels(unittest.TestCase):
    def setUp(self):
        pc = [("bike", 276), ("egg", 312), ("stink", 309), ("santa", 253), ("jimmy", 7)]
        disc = [("bike", 253), ("egg", 290), ("stink", 287), ("jimmy", 7)]
        shared = {"a.lur": lua_chunk(call("GiveAmmoToPlayer", 312))}, {"a.lur": lua_chunk(call("GiveAmmoToPlayer", 290))}
        self.models = se_models.Mapper(names_file(pc), names_file(disc), *shared)

    def test_a_number_kept_in_a_local_and_used_by_a_function(self):
        self.models.add_people({253: 509})
        self.assertEqual(chunk_numbers(self.models.fix(captured(253))[0]), [509])

    def test_every_branch_of_an_if(self):
        self.assertEqual(chunk_numbers(self.models.fix(branches(309, 312))[0]), [287, 290])

    def test_a_time_stays(self):
        self.assertEqual(chunk_numbers(self.models.fix(lua_chunk(call("Wait", 312)))[0]), [312])

    def test_a_number_left_is_told(self):
        raw = captured(253)
        self.models.add_people({253: 509})
        self.assertEqual([w[:3] for w in self.models.wrong(raw, raw)], [(253, "santa", 253)])
        self.assertEqual(self.models.wrong(raw, self.models.fix(raw)[0]), [])

    def test_the_import_stops_at_a_person_the_disc_has_not(self):
        with self.assertRaisesRegex(se_import.Failed, "3_XM.lur.*253 santa"):  # the people were left out: 253 is the disc's bike
            se_import.script_numbers(self.models, "3_XM.lur", captured(253))
        self.assertEqual(chunk_numbers(se_import.script_numbers(self.models, "x.lur", captured(7))[0]), [7])


class Doors(unittest.TestCase):
    """se_fixes.door_calls: the Opening and Closing nodes become the engine's door calls, everything else stays"""
    def test_calls(self):
        door = "/Global/Door/DoorFunctions/%s/BIKEGAR"
        k = ["PAnimSetActionNode", "Prop", door % "Opening", door % "Closing", "/Global/Other/Node", "Wait"]
        code = [x for path in (2, 3, 4, 2) for x in (abx(GETGLOBAL, 1, 0), abx(LOADK, 2, 1), abx(LOADK, 3, path), abc(CALL, 1, 3, 1))]
        kid = function(["PAnimSetActionNode", door % "Closing"], [abx(GETGLOBAL, 0, 0), abx(LOADK, 1, 1), abc(CALL, 0, 2, 1), abc(RETURN, 0, 1)])
        raw = lua_chunk(function(k, code + [abx(GETGLOBAL, 1, 5), abc(CALL, 1, 1, 1), abc(RETURN, 0, 1)], [kid, kid]))
        fixed, changed = se_fixes.door_calls(raw)
        self.assertEqual(changed, 5)
        called = [[c[ins >> 6 & 0x3FFFF][1] for ins in code if ins & 63 == GETGLOBAL] for c, code in se_models.parse(fixed)]
        self.assertEqual(called, [[b"PAnimOpenDoor", b"PAnimCloseDoor", b"PAnimSetActionNode", b"PAnimOpenDoor", b"Wait"], [b"PAnimCloseDoor"], [b"PAnimCloseDoor"]])
        self.assertEqual(se_fixes.door_calls(fixed), (fixed, 0))
        plain = lua_chunk(function(["Wait"], [abx(GETGLOBAL, 0, 0), abc(CALL, 0, 1, 1), abc(RETURN, 0, 1)]))
        self.assertEqual(se_fixes.door_calls(plain), (plain, 0))


if __name__ == "__main__":
    unittest.main()
