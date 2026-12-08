#!/usr/bin/env python3
"""Every shader of the game and the launcher, compiled for every backend in one run, outside the CMake build
(docs/SHADERS.md). Standard library only; no network.

    python3 tools/shaderc.py --list                  the shaders: source, entry, profile, defines
    python3 tools/shaderc.py --check                 compile each for every backend this machine can, validate, exit 1
                                                     on the first-listed failure (the merge gate "shaders")
    python3 tools/shaderc.py --out DIR               ... and write the headers the build writes: DIR/{msl,spirv,dxbc}/
    python3 tools/shaderc.py --compare BUILD_DIR     fail when a header differs from the one a CMake build made
    [--only WORD] [--backend msl,spirv,dxbc] [-j N] [--quiet]

The list is read from the build's own files, so nothing is listed twice: every `sa_shader(...)` line of
src/render/CMakeLists.txt (a `foreach(<var> RANGE a b)` around them is expanded) and the launcher's ui.hlsl
(launcher/CMakeLists.txt: vs_main / ps_main, SPIR-V for Vulkan 1.1). A new shader is one sa_shader() line.

The backends, each through the script the build itself runs (the same bytes):
  spirv  tools/hlsl_spirv.py (glslang); validated with spirv-val when it is found (SA_SPIRV_VAL, PATH, Homebrew)
  msl    tools/hlsl_msl.py (glslang + SPIRV-Cross); validated by the OS's Metal compiler on macOS
         (tools/shader_check/msl_check.m, the options of rhi_metal.mm: Metal 3.0, safe math, an `sa_main`)
  dxbc   tools/hlsl_dxbc.py (Windows' d3dcompiler_47.dll); elsewhere "not verified"
The compilers: SA_GLSLANG / SA_SPIRV_CROSS, else the pinned build of tools/shader_tools.py in this checkout or in the
main checkout of a worktree, else glslang on the PATH (Vulkan only: SPIRV-Cross comes from the pinned build). With
none of them --check says "skipped" and passes: a fresh clone has no compilers until its first build.
"""
import argparse
import concurrent.futures
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hlsl_msl  # noqa: E402
import hlsl_spirv  # noqa: E402
import sa_paths  # noqa: E402
import shader_tools  # noqa: E402

ROOT = sa_paths.ROOT
TOOLS = os.path.join(ROOT, "tools")

RENDER_CMAKE = os.path.join(ROOT, "src", "render", "CMakeLists.txt")
LAUNCHER_UI = os.path.join(ROOT, "launcher", "render", "d3d11", "ui.hlsl")
MSL_CHECK_SOURCE = os.path.join(TOOLS, "shader_check", "msl_check.m")
BACKENDS = ("spirv", "msl", "dxbc")
IS_WINDOWS = sys.platform == "win32"
IS_MACOS = sys.platform == "darwin"


class Shader:
    """One compiled entry point: what an sa_shader() line says."""

    def __init__(self, source, entry, profile, name, header, defines, spirv_env="vulkan1.3", spirv_name=None,
                 msl_name=None, group="render"):
        self.source, self.entry, self.profile, self.name, self.header = source, entry, profile, name, header
        self.defines = list(defines)
        self.stage = "vert" if profile.startswith("vs") else "frag"
        self.spirv_env = spirv_env
        self.spirv_name = spirv_name or name + "_spv"
        self.msl_name = msl_name or name + "_msl"
        self.group = group

    def header_for(self, backend):
        """The header's file name as the build writes it (the launcher's carry the backend in the name)."""
        if self.group == "launcher" and backend != "dxbc":
            return self.header.replace(".h", ".%s.h" % ("spv" if backend == "spirv" else "msl"))
        return self.header

    def label(self):
        return "%s %s %s%s" % (self.group, os.path.relpath(self.source, ROOT).replace(os.sep, "/"), self.entry,
                               "".join(" " + d for d in self.defines))


def _strip_comments(text):
    return "\n".join(line.split("#", 1)[0] for line in text.splitlines())


def render_shaders(cmake_path=RENDER_CMAKE):
    """The sa_shader() calls of src/render/CMakeLists.txt, foreach(<var> RANGE a b) loops expanded."""
    text = _strip_comments(open(cmake_path, encoding="utf-8").read())
    base = os.path.dirname(cmake_path)
    out = []
    pos = 0
    loop = re.compile(r"foreach\(\s*(\w+)\s+RANGE\s+(\d+)\s+(\d+)\s*\)(.*?)endforeach\(\s*\)", re.S)
    call = re.compile(r"(?<![\w])sa_shader\(([^)]*)\)")

    def calls(body, env):
        for m in call.finditer(body):
            args = m.group(1).split()
            for var, value in env.items():
                args = [a.replace("${%s}" % var, str(value)) for a in args]
            if len(args) < 5 or any("${" in a for a in args):
                raise ValueError("unreadable sa_shader() call in %s: %s" % (cmake_path, m.group(0)))
            source, entry, profile, name, header = args[:5]
            out.append(Shader(os.path.join(base, source), entry, profile, name, header, args[5:]))

    for m in loop.finditer(text):
        calls(text[pos:m.start()], {})
        for value in range(int(m.group(2)), int(m.group(3)) + 1):
            calls(m.group(4), {m.group(1): value})
        pos = m.end()
    calls(text[pos:], {})
    # the function's own definition line has no call to skip: `function(sa_shader ...)` does not match `sa_shader(`
    return out


def launcher_shaders():
    """The launcher's ui.hlsl (launcher/CMakeLists.txt: g_ui_<stage>, SM 4.0, SPIR-V for Vulkan 1.1)."""
    return [Shader(LAUNCHER_UI, "%s_main" % s, "%s_4_0" % s, "g_ui_%s" % s, "ui_%s.h" % s, [], spirv_env="vulkan1.1",
                   group="launcher") for s in ("vs", "ps")]


def all_shaders():
    return render_shaders() + launcher_shaders()


# ---- the compilers ------------------------------------------------------------------------------------------------

def find_compilers():
    """({"glslang": path|None, "spirv_cross": path|None, "spirv_val": path|None}, where they came from)."""
    env_g, env_c = os.environ.get("SA_GLSLANG"), os.environ.get("SA_SPIRV_CROSS")
    progs, origin = {"glslang": env_g, "spirv_cross": env_c}, "SA_GLSLANG / SA_SPIRV_CROSS"
    if not (env_g and env_c):
        main_out = os.path.join(sa_paths.main_checkout(ROOT), "build", "build-tools", "shader-tools")
        for out, what in ((shader_tools.OUT, "pinned build (this checkout)"), (main_out, "pinned build (main checkout)")):
            pinned = shader_tools.current(out)
            if pinned:
                progs = {"glslang": env_g or pinned["glslang"], "spirv_cross": env_c or pinned["spirv_cross"]}
                origin = what
                break
        else:
            progs = {"glslang": env_g or shutil.which("glslang") or shutil.which("glslangValidator"),
                     "spirv_cross": env_c or shutil.which("spirv-cross")}
            origin = "PATH (not the pinned versions: output may differ from a build's)"
    progs["spirv_val"] = os.environ.get("SA_SPIRV_VAL") or shutil.which("spirv-val") or next(
        (p for p in ("/opt/homebrew/bin/spirv-val", "/usr/local/bin/spirv-val") if os.path.isfile(p)), None)
    return progs, origin


def msl_checker(cache_dir):
    """The Metal checker program (built with clang when its source changed), or None off macOS / without clang."""
    if not IS_MACOS:
        return None
    with open(MSL_CHECK_SOURCE, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()[:16]
    exe = os.path.join(cache_dir, "msl_check-" + digest)
    if os.path.isfile(exe):
        return exe
    os.makedirs(cache_dir, exist_ok=True)
    tmp = exe + ".tmp%d" % os.getpid()
    cmd = ["xcrun", "clang", "-fobjc-arc", "-O1", "-o", tmp, MSL_CHECK_SOURCE, "-framework", "Metal", "-framework",
           "Foundation"]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout + result.stderr)
        return None
    os.replace(tmp, exe)
    return exe


# ---- one shader ---------------------------------------------------------------------------------------------------

def compile_one(shader, backend, progs, workdir):
    """(header lines' text, raw artefact bytes) for one backend. Raises hlsl_spirv.ShaderError."""
    if backend == "spirv":
        words = hlsl_spirv.compile_spirv(progs["glslang"], shader.stage, shader.entry, shader.source, workdir,
                                         hlsl_spirv.vulkan_args(shader.spirv_env, shader.defines))
        path = os.path.join(workdir, "h")
        hlsl_spirv.write_header(path, shader.spirv_name, words, shader.source)
        raw = struct.pack("<%dI" % len(words), *words)
    elif backend == "msl":
        msl = hlsl_msl.compile_msl(progs["glslang"], progs["spirv_cross"], shader.stage, shader.entry, shader.defines,
                                   shader.source, workdir)
        path = os.path.join(workdir, "h")
        hlsl_msl.write_header(path, shader.msl_name, msl, shader.source, shader.entry, shader.defines)
        raw = msl.encode("utf-8")
    else:
        import hlsl_dxbc
        try:
            data = hlsl_dxbc.compile_dxbc(os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32",
                                                       "d3dcompiler_47.dll"), shader.source, shader.entry,
                                          shader.profile, shader.defines)
        except SystemExit as e:
            raise hlsl_spirv.ShaderError(str(e))
        path = os.path.join(workdir, "h")
        hlsl_dxbc.write_header(path, shader.name, data, shader.source, shader.entry)
        raw = data
    with open(path, "rb") as f:
        header = f.read()
    os.remove(path)
    return header, raw


def validate(shader, backend, raw, progs, msl_check, workdir):
    """None when valid (or nothing to validate with: then 'unchecked'), else the validator's message."""
    if backend == "spirv":
        if not progs.get("spirv_val"):
            return "unchecked"
        path = os.path.join(workdir, "v.spv")
        with open(path, "wb") as f:
            f.write(raw)
        r = subprocess.run([progs["spirv_val"], "--target-env", shader.spirv_env, path], capture_output=True, text=True)
        os.remove(path)
        return None if r.returncode == 0 else "spirv-val: " + (r.stdout + r.stderr).strip()
    if backend == "msl":
        if not msl_check:
            return "unchecked"
        path = os.path.join(workdir, "v.metal")
        with open(path, "wb") as f:
            f.write(raw)
        r = subprocess.run([msl_check, path], capture_output=True, text=True)
        os.remove(path)
        if r.returncode == 2:  # no Metal device (a VM, a CI runner): nothing to compile with
            return "unchecked"
        return None if r.returncode == 0 else "Metal: " + (r.stdout + r.stderr).strip()
    return None  # DXBC: D3DCompile already is the device's own compiler


def backends_here(progs, wanted):
    """{backend: reason it cannot run here or None}."""
    out = {}
    for b in wanted:
        if b == "dxbc":
            out[b] = None if IS_WINDOWS else "not verified: D3DCompile (d3dcompiler_47.dll) runs on Windows only"
        elif not progs.get("glslang"):
            out[b] = "skipped: no glslang (python3 tools/shader_tools.py builds the pinned one)"
        elif b == "msl" and not progs.get("spirv_cross"):
            out[b] = "skipped: no spirv-cross (python3 tools/shader_tools.py builds the pinned one)"
        else:
            out[b] = None
    return out


def run(shaders, wanted, progs, jobs, out_dir=None, quiet=False):
    """Compiles and validates; returns (results {(i, backend): (header, error, note)}, availability)."""
    avail = backends_here(progs, wanted)
    active = [b for b in wanted if avail[b] is None]
    cache = os.path.join(ROOT, "build", "cache")
    msl_check = msl_checker(cache) if "msl" in active else None
    results = {}
    scratch = tempfile.mkdtemp(prefix="shaderc.")

    def task(i, backend):
        work = tempfile.mkdtemp(dir=scratch)
        try:
            header, raw = compile_one(shaders[i], backend, progs, work)
        except hlsl_spirv.ShaderError as e:
            return i, backend, None, "%s\n%s" % (e, e.log.strip()), None
        problem = validate(shaders[i], backend, raw, progs, msl_check, work)
        if problem == "unchecked":
            return i, backend, header, None, "compiled, not validated"
        return i, backend, header, problem, None

    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            futures = [pool.submit(task, i, b) for i in range(len(shaders)) for b in active]
            for fut in concurrent.futures.as_completed(futures):
                i, b, header, error, note = fut.result()
                results[(i, b)] = (header, error, note)
                if out_dir and header is not None and not error:
                    folder = os.path.join(out_dir, shaders[i].group, b)
                    os.makedirs(folder, exist_ok=True)
                    with open(os.path.join(folder, shaders[i].header_for(b)), "wb") as f:
                        f.write(header)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    return results, avail


def compare_headers(shaders, results, build_dir):
    """Lines naming each header that differs from (or is missing in) a CMake build's src/render/shaders/<backend>/."""
    diffs, same = [], 0
    for (i, b), (header, error, _) in sorted(results.items()):
        s = shaders[i]
        if s.group != "render" or header is None:
            continue
        theirs = os.path.join(build_dir, "src", "render", "shaders", b, s.header)
        if not os.path.isfile(theirs):
            continue
        with open(theirs, "rb") as f:
            if f.read() == header:
                same += 1
            else:
                diffs.append("differs: %s/%s" % (b, s.header))
    return same, diffs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--out")
    ap.add_argument("--compare", metavar="BUILD_DIR", help="a CMake build folder (e.g. build/release)")
    ap.add_argument("--only", help="only shaders whose source / entry / header contains this")
    ap.add_argument("--backend", default=",".join(BACKENDS))
    ap.add_argument("-j", type=int, default=min(8, os.cpu_count() or 4))
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()

    shaders = all_shaders()
    if a.only:
        shaders = [s for s in shaders if a.only in s.label() or a.only in s.header]
    if a.list:
        for s in shaders:
            print("%-9s %-34s %-16s %-7s %s" % (s.group, os.path.relpath(s.source, ROOT), s.entry, s.profile,
                                                " ".join(s.defines)))
        print("%d shaders" % len(shaders))
        return 0
    if not (a.check or a.out or a.compare):
        ap.error("one of --list, --check, --out, --compare")
    wanted = [b.strip() for b in a.backend.split(",") if b.strip()]
    if any(b not in BACKENDS for b in wanted):
        ap.error("--backend takes %s" % ",".join(BACKENDS))
    progs, origin = find_compilers()
    if not a.quiet:
        print("compilers: %s (glslang %s, spirv-cross %s, spirv-val %s)" % (
            origin, progs["glslang"] or "-", progs["spirv_cross"] or "-", progs["spirv_val"] or "-"))
    results, avail = run(shaders, wanted, progs, max(1, a.j), a.out, a.quiet)

    failures = [(shaders[i], b, err) for (i, b), (_, err, _) in sorted(results.items()) if err]
    status = []
    for b in wanted:
        if avail[b]:
            status.append("%s %s" % (b, avail[b]))
            continue
        done = [(i, r) for (i, bb), r in results.items() if bb == b]
        bad = sum(1 for _, r in done if r[1])
        unval = sum(1 for _, r in done if r[2])
        note = ", %d FAILED" % bad if bad else ""
        note += ", %d not validated (no %s)" % (unval, "spirv-val" if b == "spirv" else "Metal device / checker") \
            if unval else ("" if bad else ", validated")
        status.append("%s %d/%d ok%s" % (b, len(done) - bad, len(done), note))
    for s, b, err in failures:
        print("FAIL %s [%s]\n%s" % (s.label(), b, "\n".join("    " + l for l in err.splitlines()[:30])))
    rc = 1 if failures else 0
    if a.compare:
        same, diffs = compare_headers(shaders, results, a.compare)
        for d in diffs:
            print(d)
        print("compare with %s: %d headers identical, %d differ" % (a.compare, same, len(diffs)))
        rc = rc or (1 if diffs or not same else 0)
    print("shaders: %d entry points; %s" % (len(shaders), "; ".join(status)))
    return rc


if __name__ == "__main__":
    sys.exit(main())
