#!/usr/bin/env python3
"""The animation blend chain's C++ versions (src/game/sa_ee_anim.h) give the same numbers as the converted game code (docs/PERFORMANCE.md "What a
native version leaves behind": SA_QUAT_MATRIX_NATIVE, SA_ANIM_NODE_NATIVE, SA_ANIM_BLEND_NATIVE).

    python3 tools/anim_native_check.py [--cases 3000000] [--seed 1] [--pieces quat,node,blend] [--tree build/release] [--bench] [--negative]

Compiles tests/anim_native/anim_native_test.cpp together with the converted functions of the local build (generated/ee, never committed) and
the header, with the options the game itself is compiled with, runs both versions on made-up registers and memory and compares the whole
context (but the temporaries a caller never reads) and memory. Skips with a message where the generated code or the configured build is
missing. --bench: nanoseconds per call, the game's second version (SA_FAST_FUNCS) against the C++ one (a microbenchmark, not a frame rate).
--negative: the same test on copies of the header with one rounding / one operand changed on purpose; every one has to be caught.
Exit 1 on a difference (or on a change that was not caught).
"""
import argparse
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import recompile  # noqa: E402
import toolchain as tc  # noqa: E402
import guest_fast_check as gfc  # noqa: E402

HEADER = os.path.join(tc.ROOT, "src", "game", "sa_ee_anim.h")
LIBC = os.path.join(tc.ROOT, "third_party", "PS2Recomp", "ps2xRuntime", "src", "lib", "Kernel", "Stubs", "LibC.cpp")
FUNCTIONS = {  # the converted functions the test needs, by address (generated/ee/fn_<ADDR>_0x<addr>.cpp)
    "slerp": 0x107650, "sin": 0x53B178, "rem_pio2": 0x537C48, "kernel_sin": 0x539AE0, "kernel_cos": 0x539128,
    "advance": 0x105E30, "node": 0x105BA0, "quat": 0x10E8D0, "blend": 0x103080,
}
# lines of the runtime's sine stubs that sa_ee_anim.h and the test copy (a change there has to come here too)
STUB_LINES = [
    "ctx->f[0] = ::sinf(x + (iy != 0 ? y : 0.0f));",
    "ctx->f[0] = ::cosf(x + y);",
    "constexpr float kHalfPi = kPi * 0.5f;",
    "constexpr float kInvHalfPi = 2.0f / kPi;",
    "const int32_t n = big ? bigTurns : static_cast<int32_t>(std::nearbyintf(x * kInvHalfPi));",
    "const float y0 = big ? rest : x - (static_cast<float>(n) * kHalfPi);",
    "const float y1 = 0.0f;",
]
# one rounding or operand changed on purpose (the header's text -> its changed text); each must make the test fail
MUTATIONS = [
    ("quat: f3 = 1 - f1 becomes 1 + f1", "f3 = ps2_fsub(f2, f1);", "f3 = ps2_fadd(f2, f1);"),
    ("node: t * (to - from) becomes t * (from - to)", "ps2_fmul(t, ps2_fsub(f0, f3))", "ps2_fmul(t, ps2_fsub(f3, f0))"),
    ("slerp: the second weight loses its sign", "s1 = ps2_fmul(scale, -f0); // neg.s then mul.s", "s1 = ps2_fmul(scale, f0);"),
    ("node: the weight is applied in float arithmetic of the host", "out.putPosition(1, ps2_fmul(y, f20));", "out.putPosition(1, ps2_fmul(y, f20) * 1.0000001f);"),
    ("scratchpad: an access loses bit 2 of its address", "return g_ps2ScratchpadHost + offset;", "return g_ps2ScratchpadHost + (offset & ~4u);"),
    ("scratchpad: refused as it was before", "if (spr && offset < PS2_SCRATCHPAD_SIZE", "if (false && spr && offset < PS2_SCRATCHPAD_SIZE"),
    ("blend: a list entry is moved on by 0x1C, not 0x18", "m.store<uint32_t>(at, pointer + 0x18u);", "m.store<uint32_t>(at, pointer + 0x1Cu);"),
    ("blend: the weights of the positions add up wrongly", "f21 = ps2_fadd(f21, m.number(", "f21 = ps2_fsub(f21, m.number("),
    ("blend: the normalising leaves out the last lane", "sum[i] = ps2_fmul(sum[i], scale);", "sum[i] = i < 3 ? ps2_fmul(sum[i], scale) : sum[i];"),
]


def generated(name):
    ee = os.path.join(recompile.generated_root(), "ee")
    for f in os.listdir(ee):
        if re.fullmatch(r"fn_%08X_0x%x\.cpp" % (name, name), f, re.I):
            return ee, f
    return ee, None


def fast_versions(addresses):
    """The second versions (generated/fast/fast_part*.cpp, what the game runs with SA_FAST_FUNCS) of these functions, as one file's text"""
    root = os.path.join(recompile.generated_root(), "fast")
    found = {}
    for f in sorted(os.listdir(root)) if os.path.isdir(root) else []:
        if not f.startswith("fast_part"):
            continue
        with open(os.path.join(root, f), encoding="utf-8") as h:
            text = h.read()
        for address in addresses:
            m = re.search(r"^// 0x%x - 0x[0-9a-f]+\n(PS2_GUEST_CC void fast_%08X\(.*?^\})" % (address, address), text, re.M | re.S | re.I)
            if m:
                found[address] = m.group(1)
    return found


def anim_program(header, with_blend, out):
    ee = os.path.join(recompile.generated_root(), "ee")
    lines = ['#include "%s"' % h for h in gfc.HEADERS]
    lines.append('#include "guest_fast_rig.h"')
    names = []
    for key, address in FUNCTIONS.items():
        _, f = generated(address)
        if not f:
            sys.exit("anim_native_check: no converted code for 0x%X in %s" % (address, ee))
        lines.append('#include "%s"' % f)
        names.append((address, f[:-4]))
    fast = fast_versions([a for k, a in FUNCTIONS.items() if k in ("slerp", "sin", "advance", "node", "quat", "blend")])
    fast_file = os.path.join(out, "fast_versions.cpp")
    with open(fast_file, "w", encoding="utf-8") as f:
        f.write('#include "runtime/ps2_fast_functions.h"\n#include "ps2_recompiled_functions.h"\n' + "\n".join(fast.values()) + "\n")
    if fast:
        lines.append('#include "%s"' % fast_file.replace(os.sep, "/"))
    lines.append('#include "%s"' % header.replace(os.sep, "/"))
    if with_blend:
        lines.append("#define ANIM_HAVE_BLEND 1")
    lines.append('#include "anim_native_test.cpp"')
    lines += ["const uint32_t g_ps2RecompiledFunctionTableBase = %du;" % gfc.BASE, "const uint32_t g_ps2RecompiledFunctionTableEnd = %du;" % gfc.END,
              "const uint32_t g_ps2RecompiledFunctionTableSlotCount = %du;" % ((gfc.END - gfc.BASE) // 4),
              "PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[%d] = {};" % ((gfc.END - gfc.BASE) // 4)]
    by = {a: n for a, n in names}
    entries = ",".join("{%du, %s}" % (a, n) for a, n in names)
    fast_entries = ",".join("{%du, fast_%08X}" % (a, a) for a in fast)
    def pick(address):
        return "fast_%08X" % address if address in fast else "nullptr"
    f = FUNCTIONS
    lines.append("int main(int argc, char **argv) { return anim_test::run(argc, argv, g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableBase, {%s}, {%s}, "
                 "{%s, %s, %s, %s, %s, %s, %s, %s, %s, %s}); }" % (
                     entries, fast_entries, by[f["quat"]], by[f["node"]], by[f["blend"]], by[f["sin"]],
                     pick(f["quat"]), pick(f["node"]), pick(f["blend"]), pick(f["sin"]), pick(f["slerp"]), pick(f["advance"])))
    return "\n".join(lines) + "\n"


def compile_driver(tag, header, args, with_blend):
    out = os.path.join(tc.BUILD, "anim_native_check")
    os.makedirs(out, exist_ok=True)
    source, exe = os.path.join(out, tag + ".cpp"), os.path.join(out, tc.exe(tag))
    with open(source, "w", encoding="utf-8") as f:
        f.write(anim_program(header, with_blend, out))
    ee = os.path.join(recompile.generated_root(), "ee")
    flags = gfc.command(args.tree) + ["-w", "-O2", "-I" + ee, "-I" + os.path.join(gfc.RUNTIME, "host_include"), "-I" + os.path.join(tc.ROOT, "tests", "guest_fast"),
                                      "-I" + os.path.join(tc.ROOT, "tests", "anim_native")]
    if subprocess.call(flags + [source, "-o", exe], env=tc.build_env()) != 0:
        sys.exit("anim_native_check: the %s program did not build" % tag)
    return exe


HOOKED = {"anim node": ("kFnAnimNode", 0x105BA0), "anim blend": ("kFnAnimBlend", 0x103080)}  # sa_ee_scene.cpp's pieces: sa_addr.h name, address


def hookable(verbose=True):
    """Can the hook on these addresses be reached? A hook replaces the function table's entry of an address (PS2Runtime::replaceFunction), and
    generated code calls through that table (dispatchGuestBranch) - unless some caller calls the C++ function itself or jumps into it. So:
    the address is the start of a generated function with its own table entry, sa_addr.h names the same address, and in generated/ee and
    generated/fast every reference to it is a dispatchGuestBranch / a `ctx->pc =` hand-over (which the scheduler resolves through the table).
    A direct call of fn_<ADDR> / fast_<ADDR> anywhere else is a caller that no hook sees. Returns the number of problems."""
    gen = recompile.generated_root()
    problems = 0
    with open(os.path.join(tc.ROOT, "src", "game", "sa_addr.h"), encoding="utf-8") as f:
        addr_h = f.read()
    registered = ""
    ee = os.path.join(gen, "ee")
    for name in sorted(os.listdir(ee)):
        if name.startswith("register_functions_part"):
            with open(os.path.join(ee, name), encoding="utf-8") as f:
                registered += f.read()
    for piece, (symbol, address) in HOOKED.items():
        m = re.search(r"\b%s\s*=\s*0x([0-9A-Fa-f]+)u" % symbol, addr_h) or re.search(r"\b%s\s*=\s*0x[0-9A-Fa-f]+u(?:,[^;]*?)?\b%s\s*=\s*0x([0-9A-Fa-f]+)u" % ("kFnQuatMatrix", symbol), addr_h, re.S)
        if not m or int(m.group(1), 16) != address:
            print("hookable: %s: sa_addr.h %s is not 0x%X" % (piece, symbol, address))
            problems += 1
        fn = "fn_%08X_0x%x" % (address, address)
        if not re.search(r"\{\d+u, %s\}, // 0x%x\b" % (fn, address), registered):
            print("hookable: %s: 0x%X has no entry of its own in the generated function table (register_functions_part*.cpp)" % (piece, address))
            problems += 1
        direct, tables, via_dispatch, hand_over, other = [], 0, 0, 0, []
        for sub in ("ee", "fast"):
            folder = os.path.join(gen, sub)
            for name in sorted(os.listdir(folder)):
                if not name.endswith((".cpp", ".h")) or name.startswith("register_functions") or name in ("fast_table.cpp", "ps2_recompiled_functions.h"):
                    continue
                with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
                    lines = f.read().split("\n")
                for number, line in enumerate(lines, 1):
                    if re.search(r"\b(fn_%08X_0x%x|fast_%08X)\s*\(" % (address, address, address), line) and not re.match(r"\s*PS2_GUEST_CC void ", line):
                        direct.append("%s:%d" % (name, number))
                    elif "0x%Xu" % address in line:
                        if "dispatchGuestBranch" in line:
                            via_dispatch += 1
                        elif re.search(r"ctx->pc = 0x%Xu;" % address, line):
                            hand_over += 1
                        else:
                            other.append("%s:%d" % (name, number))
        if verbose:
            print("hookable: %s 0x%X: %d calls through dispatchGuestBranch, %d hand-overs (ctx->pc = ..), %d direct C++ calls, %d other references" %
                  (piece, address, via_dispatch, hand_over, len(direct), len(other)))
        if direct:
            print("hookable: %s: called directly (a hook never sees these): %s" % (piece, ", ".join(direct[:10])))
            problems += 1
        if via_dispatch == 0:
            print("hookable: %s: nothing calls it through the function table" % piece)
            problems += 1
    return problems


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--tree", default=tc.BUILD_DIR)
    p.add_argument("--cases", type=int, default=3000000)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--pieces", default="quat,sin,node,blend")
    p.add_argument("--bench", action="store_true")
    p.add_argument("--negative", action="store_true")
    p.add_argument("--hookable", action="store_true", help="only check that the pieces' addresses can be hooked (needs the generated code)")
    a = p.parse_args()
    ee = os.path.join(recompile.generated_root(), "ee")
    if not os.path.isdir(ee) or not os.path.isfile(os.path.join(a.tree, "compile_commands.json")):
        print("anim_native_check: SKIPPED - needs the converted code (%s) and a configured build (%s); run tools/build.py first" % (ee, a.tree))
        return 0
    if hookable():
        return 1
    if a.hookable:
        return 0
    os.environ.setdefault("TEMP", os.path.join(tc.ROOT, "..", "tmp"))
    with open(LIBC, encoding="utf-8") as f:
        libc = f.read()
    gone = [line for line in STUB_LINES if line not in libc]
    if gone:
        print("anim_native_check: LibC.cpp no longer has these lines of the sine stubs (sa_ee_anim.h and the test copy them): %s" % gone)
        return 1
    with open(HEADER, encoding="utf-8") as f:
        text = f.read()
    with_blend = "inline bool animBlend" in text
    if a.negative:
        out = os.path.join(tc.BUILD, "anim_native_check")
        os.makedirs(out, exist_ok=True)
        missed = 0
        for name, old, new in MUTATIONS:
            if old not in text:
                print("anim_native_check: mutation '%s': the header has no text %r" % (name, old))
                missed += 1
                continue
            copy = os.path.join(out, "sa_ee_anim_broken.h")
            with open(copy, "w", encoding="utf-8") as f:
                f.write(text.replace(old, new, 1))
            exe = compile_driver("negative", copy, a, with_blend)
            code = subprocess.call([exe, "--cases", str(min(a.cases, 400000)), "--seed", str(a.seed), "--pieces", a.pieces], env=tc.build_env())
            print("negative check '%s': %s" % (name, "caught" if code else "NOT CAUGHT"))
            missed += code == 0
        return 1 if missed else 0
    exe = compile_driver("anim_native", HEADER, a, with_blend)
    cmd = [exe, "--cases", str(a.cases), "--seed", str(a.seed), "--pieces", a.pieces]
    if a.bench:
        cmd.append("--bench")
    return subprocess.call(cmd, env=tc.build_env())


if __name__ == "__main__":
    sys.exit(main())
