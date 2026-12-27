#!/bin/sh
# What was proven in a bare container, x86-64 or ARM64 (docs/LINUX.md "AppImage"): run INSIDE a container that has no compiler, no
# Python and no development files (archlinux:latest as the SteamOS stand-in, debian:12), with the AppImage's contents
# extracted (`X.AppImage --appimage-extract`, no FUSE) at $APPDIR. Driven by tools/appimage_check.py; prints PASS / FAIL lines
# and exits non-zero at the first failure.
#
#   sh container_checks.sh APPDIR STEP...     STEP: tools | deps | polluted | launcher | loads | shots | update | build | shaders | sdl | ffmpeg | game | run | move
# APPDIR is mounted read-only (the image is read-only too); the move step runs it again from /app2, the same files at a new path.
set -u
APPDIR=$1; shift
export APPDIR
export HOME=${HOME:-/root}
eval "$(grep -E '^APP_[A-Z_]+=' "$APPDIR/AppRun")"  # which game: its folder and launcher
fail() { echo "FAIL: $*"; exit 1; }
pass() { echo "PASS: $*"; }
# a scratch data home (never the person's own), in a folder with a space in its name like RecompLauncher's "Recomp Library".
# AppRun and the steps below use the link without one that tools/sa_paths.py build-home makes
GIVEN_HOME="/work/Recomp Library/h"
mkdir -p "$GIVEN_HOME" || fail "no /work"
SA_HOME=$(SA_HOME="$GIVEN_HOME" "$APPDIR/usr/lib/sa-tools/python/bin/python3" -I -B "$APPDIR/usr/share/$APP_FOLDER/source/tools/sa_paths.py" build-home)
case $SA_HOME in ""|*" "*) fail "sa_paths.py build-home gave '$SA_HOME'" ;; esac
[ "$(readlink -f "$SA_HOME")" = "$GIVEN_HOME" ] || fail "$SA_HOME is not $GIVEN_HOME"
export SA_HOME SA_HOME_DEFAULT=$SA_HOME
# SteamOS ships without the C headers Arch and Debian's base can have: a build that reads them works here and fails on a Deck
if [ -f /.dockerenv ] && [ -f /usr/include/stdio.h ]; then rm -rf /usr/include/* 2>/dev/null && echo "note: emptied this container's /usr/include (as on SteamOS)"; fi
RUN="$APPDIR/AppRun"
[ "$(uname -m)" = aarch64 ] && ARM=1 || ARM=
LINK=$SA_HOME/appimage-tools
src=$SA_HOME/source
BUILD=$SA_HOME/release; TOOLS_DIR=$SA_HOME/build-tools; PROGRAM=sa
OWN=; OWN_DISC=; [ "$APP_TOOLS" = tools ] || OWN=1  # a game with scripts of its own (Bully): it is built in the source, build/<game>
if [ -n "$OWN" ]; then
    PROGRAM=$APP_ID; GAME_BUILD=$src/build/$APP_ID
    BUILD=$GAME_BUILD/release; TOOLS_DIR=$GAME_BUILD/build-tools
fi
DISC=${DISC:-/iso/sa.iso}  # tools/appimage_check.py --iso, mounted read-only
[ -z "$OWN" ] || [ ! -f "$DISC" ] || OWN_DISC=$DISC
# a script on stdin with the environment AppRun gives the tools
image_python() { SA_BUNDLED_TOOLS=$LINK SA_CMAKE=$LINK/cmake/bin/cmake SA_NINJA=$LINK/ninja SA_NO_SLOT=1 PS2X_NO_SLOT=1 RECOMP_GAME=$APP_ID PYTHONUTF8=1 \
    PYTHONDONTWRITEBYTECODE=1 PATH=$LINK/python/bin:$LINK/llvm/bin:$LINK/bin:$LINK/cmake/bin:$PATH "$LINK/python/bin/python3" -I -B - "$@"; }
T() { /usr/bin/time -f "%e s, peak %M kB" "$@" 2>&1; }   # not everywhere: falls back below
command -v /usr/bin/time >/dev/null 2>&1 || T() { "$@"; }

for step in "$@"; do
    case $step in
    tools)
        # nothing of these is installed in the container
        for t in clang gcc cc python3 cmake ninja make pkg-config glslangValidator; do
            command -v $t >/dev/null 2>&1 && echo "note: the container has $t"
        done
        "$RUN" --version >/work/version.txt 2>&1 || { cat /work/version.txt; fail "AppRun --version"; }
        pass "AppRun starts (VERSION $(cat /work/version.txt))"
        [ -L "$LINK" ] || fail "no link $LINK"
        pass "stable link $LINK -> $(readlink "$LINK")"
        for p in "llvm/bin/clang --version" "llvm/bin/ld.lld --version" "llvm/bin/llvm-ar --version" "cmake/bin/cmake --version" \
                 "ninja --version" "bin/make --version" "bin/pkgconf --version" "bin/nasm --version" "python/bin/python3 -I -c print(1)" \
                 "bin/wayland-scanner --version"; do
            [ -n "$ARM" ] && [ "${p%% *}" = bin/nasm ] && continue  # x86's assembler: not in the ARM64 image
            set -- $p
            exe=$LINK/$1; shift
            out=$(env -i PATH=/usr/bin:/bin "$exe" "$@" 2>&1 | head -1) || true
            [ -n "$out" ] || fail "$exe does not start"
            case $out in *"error while loading"*|*"not found"*) fail "$exe: $out" ;; esac
            pass "$exe: $out"
        done
        ;;
    deps)
        "$RUN" --check-deps | tee /work/deps.txt
        grep -q "all build dependencies found" /work/deps.txt || fail "--check-deps"
        pass "--check-deps: everything is there"
        "$RUN" doctor >/work/doctor.txt 2>&1; code=$?
        tail -25 /work/doctor.txt
        pass "doctor ran (exit $code)"
        ;;
    polluted)
        # what Steam does to a game: its own library path and a Python home that would break the bundled tools
        LD_LIBRARY_PATH=/nonexistent:/usr/lib PYTHONHOME=/nonexistent PYTHONPATH=/nonexistent LD_PRELOAD=/nonexistent/gameoverlayrenderer.so "$RUN" --check-deps >/work/polluted.txt 2>&1
        tail -1 /work/polluted.txt | grep -q "all build dependencies found" || fail "--check-deps with a polluted environment"
        # ld.so prints one error for every program it starts with a library that does not load: AppRun's own shell has that line, the tools must not
        n=$(grep -c "cannot be preloaded" /work/polluted.txt)
        [ "$n" -le 3 ] || fail "LD_PRELOAD reaches the tools ($n ld.so lines)"
        pass "--check-deps with LD_LIBRARY_PATH / LD_PRELOAD / PYTHONHOME / PYTHONPATH set to garbage"
        out=$(LD_LIBRARY_PATH=/nonexistent PYTHONHOME=/nonexistent "$RUN" --tool sa_paths.py --json | head -c 80)
        pass "a tool through AppRun: $out"
        ;;
    launcher)
        # the launcher is built by the bundled toolchain (the image can also carry one built the same way)
        start=$(date +%s)
        "$RUN" --build-launcher 2>&1 | tail -25
        L=$src/$APP_LAUNCHER
        [ -x "$L" ] || L=$(find "$SA_HOME/" -name "$APP_LAUNCHER" -type f | head -1)
        [ -x "$L" ] || fail "no launcher binary"
        pass "launcher built in $(( $(date +%s) - start )) s: $L ($(wc -c < "$L") bytes)"
        "$LINK/llvm/bin/llvm-readobj" --dynamic-table --needed-libs "$L" | grep -E 'RPATH|RUNPATH|NeededLibraries|^ *lib' | head -20
        if "$LINK/llvm/bin/llvm-readobj" --dynamic-table "$L" | grep -qE 'RPATH|RUNPATH'; then fail "the launcher has an RPATH/RUNPATH"; fi
        pass "no RPATH / RUNPATH in the launcher"
        grep -a -c -E "/app2?/|squashfs-root|\.mount_|appimage-tools" "$L" | sed 's/^/strings naming the image or the link: /'
        # (Flatpak Steam's folder, ~/.var/app/..., is a name the launcher looks for)
        grep -a -q -E "([^r]|^)/app/|\.mount_" "$L" && fail "the launcher names the image's path"
        pass "the launcher names no image path"
        # its libraries come from this computer (nothing of the image): which are missing in this bare container?
        env -i "$LINK/llvm/bin/llvm-readobj" --needed-libs "$L" | grep -E '^ *lib' | sed 's/^/needs: /'
        ;;
    loads)
        # the launcher binary starts: the shared libraries a Deck / desktop has (X11, Wayland, FreeType, fontconfig, D-Bus) are
        # installed into the container, as the computer would have them; the image brings none of them
        L=$src/$APP_LAUNCHER
        START=$L
        if [ ! -x "$L" ] && [ -n "$OWN" ]; then  # no launcher step before: the one the image carries, started as a player does
            L=$APPDIR/usr/lib/$APP_FOLDER/$APP_LAUNCHER; START=$RUN
        fi
        [ -x "$L" ] || fail "no launcher (run the launcher step first)"
        if command -v pacman >/dev/null 2>&1; then
            # a font too (Debian's fontconfig brings one, Arch's base has none). pacman 7 downloads as a sandboxed user, which
            # Docker's seccomp refuses ("error restricting syscalls"): then without the sandbox
            set -- libx11 libxcursor libxrandr libxkbcommon wayland freetype2 fontconfig ttf-dejavu dbus vulkan-icd-loader vulkan-swrast
            { pacman -Sy --noconfirm "$@" || pacman -Sy --noconfirm --disable-sandbox "$@"; } >/work/pkgs.log 2>&1 || { tail -5 /work/pkgs.log; fail "installing the runtime libraries"; }
        elif command -v apt-get >/dev/null 2>&1; then
            { apt-get update && apt-get install -y --no-install-recommends libx11-6 libxcursor1 libxrandr2 libxkbcommon0 libwayland-client0 \
                libwayland-cursor0 libfreetype6 libfontconfig1 libdbus-1-3 libvulkan1 mesa-vulkan-drivers; } >/work/pkgs.log 2>&1 || { tail -5 /work/pkgs.log; fail "installing the runtime libraries"; }
        fi
        missing=$(env -i "$LINK/llvm/bin/llvm-readobj" --needed-libs "$L" | grep -E '^ *lib' | sed 's/^ *//' | while read -r l; do
            [ -n "$(find /usr/lib /usr/lib64 /lib -name "$l" 2>/dev/null | head -1)" ] || echo "$l"; done)
        [ -z "$missing" ] || fail "libraries still missing: $missing"
        pass "every library the launcher links is on this computer"
        # what AppRun gives it: the bundled Python and tools first on PATH, the data home, nothing else
        out=$(timeout 600 env -i HOME=/work/home2 SA_HOME=$SA_HOME SA_BUNDLED_TOOLS=$LINK SA_CMAKE=$LINK/cmake/bin/cmake SA_NINJA=$LINK/ninja \
              PATH=$LINK/python/bin:$LINK/llvm/bin:$LINK/bin:$LINK/cmake/bin:/usr/bin:/bin "$START" --self-test ${OWN_DISC:+--iso "$OWN_DISC"} 2>&1); code=$?
        [ -z "$OWN_DISC" ] || echo "$out" | grep -a -i "disc"
        echo "$out" | tail -25
        [ $code -eq 0 ] || fail "$APP_LAUNCHER --self-test exited $code"
        pass "$APP_LAUNCHER --self-test passed, started by ${START##*/} (repository, tools, disc check, the packaging guard, renderer and fonts offscreen)${OWN_DISC:+; disc: $OWN_DISC}"
        ;;
    build)
        # CMake configure of the game's tree (with no generated code CMake configures the recompiler and analyzer only), then
        # real C++ files: the recompiler (PS2Recomp, fmt, libdwarf, rabbitizer ...) compiled and linked with the bundled toolchain
        start=$(date +%s)
        if [ -n "$OWN" ]; then  # its build.py builds the game only: the step of its recompile.py that needs no disc
            "$RUN" --version >/dev/null || fail "AppRun --version"
            image_python "$src/$APP_TOOLS" >/work/recompiler-build.log 2>&1 <<'EOP' || { tail -30 /work/recompiler-build.log; fail "the recompiler does not build"; }
import sys
sys.path.insert(0, sys.argv[1])
import toolchain as tc
import recompile
recompile.build_converter(tc.build_env())
EOP
            tail -12 /work/recompiler-build.log
        else
            "$RUN" --tool build.py --target ps2_recomp 2>&1 | tail -30
        fi
        [ -f "$BUILD/build.ninja" ] || fail "configure of the game's tree: no build.ninja"
        pass "configure + ps2_recomp built in $(( $(date +%s) - start )) s"
        pass "$(find "$BUILD" -name '*.o' -o -name '*.obj' | wc -l) object files, $(find "$BUILD" -name '*.a' | wc -l) archives"
        exe=$(find "$BUILD" -name ps2xRecomp -type f | head -1)
        [ -x "$exe" ] || exe=$(find "$BUILD" -type f -perm -u+x -name 'ps2*' | head -1)
        pass "recompiler: $exe ($(wc -c < "$exe") bytes)"
        "$exe" --help 2>&1 | head -2
        if "$LINK/llvm/bin/llvm-readobj" --dynamic-table "$exe" | grep -qE 'RPATH|RUNPATH'; then fail "the recompiler has an RPATH/RUNPATH"; fi
        pass "no RPATH / RUNPATH in the recompiler"
        # one runtime file as well: the runtime is not in this tree without generated code, and a missing size_t in it was released
        cflags=$("$LINK/python/bin/python3" -I -c "import sys; sys.path.insert(0, '$src/tools'); import toolchain as tc; print(tc.bundled_flags('$LINK'))")
        rt="$src/third_party/PS2Recomp/ps2xRuntime"
        if [ -n "$ARM" ]; then neon=$(find "$src/deps" "$BUILD/_deps" -name sse2neon.h 2>/dev/null | head -1); set -- "-I$(dirname "$neon")"; else set -- -mavx2; fi
        # -include cstddef: as ps2xRuntime/CMakeLists.txt gives every C++ file of the runtime (ps2_vu1.h names size_t and stays as it is)
        # shellcheck disable=SC2086
        "$LINK/llvm/bin/clang++" $cflags -std=c++20 -fsyntax-only -include cstddef "$@" -I"$rt/include" -I"$rt/host_include" "$rt/src/lib/vu/ps2_vu1_fast.cpp" \
            || fail "ps2_vu1_fast.cpp does not compile with the bundled toolchain"
        pass "ps2_vu1_fast.cpp compiles"
        # no path of the image in anything the build wrote that stays: caches, ninja files, objects, the binary
        # (CMake's own log of the compiler checks, CMakeConfigureLog.yaml, quotes the real path and is never read again)
        # and CMake's unused C++ module scan rules (rules.ninja: a rule for clang-scan-deps, which is not in the image, with clang's
        # real resource dir; nothing runs it because the project has no C++ modules)
        bad=$(grep -rl -E "/app2?/|squashfs-root|\.mount_" "$BUILD" "$exe" 2>/dev/null | grep -v CMakeConfigureLog | grep -v 'rules.ninja$' | grep -v 'Compiler.cmake$' | head -5)
        # CMakeCXXCompiler.cmake records clang's resource dir (the real path of the mount), used only by that module scan
        for f in $(find "$BUILD/CMakeFiles" -name 'CMake*Compiler.cmake'); do
            grep -v CLANG_RESOURCE_DIR "$f" | grep -q -E "/app2?/|squashfs-root|\.mount_" && bad="$bad $f"
        done
        for f in $(find "$BUILD" -name rules.ninja); do
            grep -v CLANG_SCAN_DEPS "$f" | grep -q -E "/app2?/|squashfs-root|\.mount_" && bad="$bad $f"
        done
        [ -z "$bad" ] || { echo "$bad"; fail "build files name the image's path"; }
        pass "no build file names the image's path (CMakeCache, build.ninja, objects, the binary)"
        grep -E '^(CMAKE_COMMAND|CMAKE_CXX_COMPILER|CMAKE_SYSROOT|CMAKE_SKIP_RPATH|CMAKE_LINKER_TYPE)' "$BUILD/CMakeCache.txt"
        ;;
    shaders)
        # the project's HLSL compiled to SPIR-V by the glslang the build made from deps/ (the launcher's build did the same)
        g=$(find "$TOOLS_DIR" -name glslang -type f | head -1)
        [ -x "$g" ] || fail "no glslang built"
        for spec in "present.hlsl vs_main vert kPresentVS" "present.hlsl ps_main frag kPresentPS" "gs_draw.hlsl vs_world vert kGsWorldVS" "gs_draw.hlsl ps_main frag kGsDrawPS"; do
            set -- $spec
            "$LINK/python/bin/python3" -I "$src/tools/hlsl_spirv.py" --glslang "$g" --stage $3 --entry $2 --name ${4}_spv \
                --out /work/$4.h -D DUAL_SOURCE=0 -D SAMPLE_MODE=0 "$src/src/render/shaders/$1" || fail "shader $1 $2"
            pass "shader $1 $2: $(wc -c < /work/$4.h) bytes of SPIR-V header"
        done
        ;;
    sdl)
        # SDL3 (the project's own copy in deps/) built with the bundled toolchain and ThinLTO, then a small SDL3 + Vulkan program
        # linked with ThinLTO against it
        start=$(date +%s)
        # the defines come from tools/toolchain.py as a list (one of them holds spaces), so Python starts CMake
        "$LINK/python/bin/python3" -I - "$LINK" "$src" > /work/sdl-configure.log 2>&1 <<'EOP' || { tail -30 /work/sdl-configure.log; fail "SDL3 configure"; }
import os, subprocess, sys
link, src = sys.argv[1:3]
sys.path.insert(0, os.path.join(src, "tools"))
import toolchain as tc
cmd = [link + "/cmake/bin/cmake", "-G", "Ninja", "-S", src + "/deps/SDL3", "-B", "/work/sdl-build", "-DCMAKE_MAKE_PROGRAM=" + link + "/ninja"]
cmd += tc.bundled_defines(link)
cmd += ["-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_FLAGS_RELEASE=-O2 -flto=thin", "-DSDL_STATIC=ON", "-DSDL_SHARED=OFF", "-DSDL_TESTS=OFF",
        "-DSDL_EXAMPLES=OFF", "-DSDL_INSTALL=OFF", "-DSDL_X11_XTEST=OFF"]
env = tc.bundled_env(dict(os.environ), link)
sys.exit(subprocess.call(cmd, env=env))
EOP
        grep -E -i 'wayland|x11|vulkan' /work/sdl-configure.log | head -8
        "$LINK/ninja" -C /work/sdl-build > /work/sdl-build.log 2>&1 || { tail -30 /work/sdl-build.log; fail "SDL3 build"; }
        pass "SDL3 configured and built with ThinLTO in $(( $(date +%s) - start )) s"
        lib=/work/sdl-build/libSDL3.a
        inc="$src/deps/SDL3/include"; vk="$src/deps/VulkanHeaders/include"
        cat > /work/sdlvk.c <<'EOC'
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
int main(void) {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    (void)app;
    printf("SDL %d, Vulkan header %d\n", SDL_GetVersion(), VK_HEADER_VERSION);
    return 0;
}
EOC
        cflags=$("$LINK/python/bin/python3" -I -c "import sys; sys.path.insert(0, '$src/tools'); import toolchain as tc; print(tc.bundled_flags('$LINK'))")
        # shellcheck disable=SC2086
        "$LINK/llvm/bin/clang" $cflags -O2 -flto=thin -fuse-ld=lld -I"$inc" -I"$vk" /work/sdlvk.c "$lib" -ldl -lm -lpthread -o /work/sdlvk \
            || fail "SDL3 + Vulkan link"
        "$LINK/llvm/bin/llvm-readobj" --file-headers /work/sdlvk | grep -E 'Machine|Type'
        "$LINK/llvm/bin/llvm-readobj" --needed-libs /work/sdlvk | grep -E '^ *lib' | sed 's/^/needs: /'
        /work/sdlvk
        pass "SDL3 + Vulkan program linked with ThinLTO and ran"
        ;;
    ffmpeg)
        # the movies' FFmpeg: the recipe of third_party/PS2Recomp/ps2xRuntime/CMakeLists.txt (SA_FFMPEG=bundled) by hand with the
        # image's make, nasm and clang: MPEG-2 decoder + swscale, static
        mkdir -p /work/ffmpeg && cd /work/ffmpeg || fail "no /work"
        [ -d src ] || { "$LINK/cmake/bin/cmake" -E tar xJf "$src/deps/ffmpeg-7.1.2.tar.xz" && mv ffmpeg-7.1.2 src; } || fail "unpacking FFmpeg"
        cflags=$("$LINK/python/bin/python3" -I -c "import sys; sys.path.insert(0, '$src/tools'); import toolchain as tc; print(tc.bundled_flags('$LINK'))")
        start=$(date +%s)
        mkdir -p build && cd build
        if [ -n "$ARM" ]; then set -- --arch=aarch64; else set -- --arch=x86_64 --x86asmexe="$LINK/bin/nasm"; fi
        PATH=$LINK/bin:$LINK/llvm/bin:/usr/bin:/bin ../src/configure --prefix=/work/ffmpeg/install --cc="$LINK/llvm/bin/clang" \
            --ar="$LINK/llvm/bin/llvm-ar" --ranlib="$LINK/llvm/bin/llvm-ranlib" --nm="$LINK/llvm/bin/llvm-nm" --strip="$LINK/llvm/bin/llvm-strip" \
            "$@" --target-os=linux --enable-static --disable-shared --enable-pic \
            --disable-everything --enable-decoder=mpeg2video --enable-parser=mpegvideo --enable-swscale --disable-avformat \
            --disable-avdevice --disable-avfilter --disable-swresample --disable-programs --disable-doc --disable-network \
            --disable-autodetect --disable-debug "--extra-cflags=$cflags" "--extra-ldflags=$cflags -fuse-ld=lld" \
            "--host-cflags=$cflags" "--host-ldflags=$cflags -fuse-ld=lld" > /work/ffmpeg/configure.log 2>&1 \
            || { tail -20 /work/ffmpeg/configure.log; fail "FFmpeg configure"; }
        PATH=$LINK/bin:$LINK/llvm/bin:/usr/bin:/bin "$LINK/bin/make" -j"$(nproc)" > /work/ffmpeg/make.log 2>&1 || { tail -20 /work/ffmpeg/make.log; fail "FFmpeg make"; }
        PATH=$LINK/bin:$LINK/llvm/bin:/usr/bin:/bin "$LINK/bin/make" install > /work/ffmpeg/install.log 2>&1 || fail "FFmpeg install"
        ls -la /work/ffmpeg/install/lib/*.a
        grep -E 'x86asm|nasm|ASM' /work/ffmpeg/configure.log | head -3
        grep -a -l -E "/app2?/|\.mount_" /work/ffmpeg/install/lib/*.a && fail "FFmpeg names the image's path"
        pass "FFmpeg 7.1.2 (MPEG-2 + swscale) built static with the image's make, nasm and clang in $(( $(date +%s) - start )) s; no image path in it"
        ;;
    game)
        # the game as a player builds it: the disc is translated (recompiler), then the whole game compiled and linked, with only
        # the tools of the image (the container has no compiler); $DISC is the disc, mounted read-only
        [ -f "$DISC" ] || fail "no $DISC (appimage_check.py --iso DISC)"
        start=$(date +%s)
        "$RUN" --tool build.py --recompile "$DISC" ${SA_CHECK_BUILD_ARGS:-} > /work/game-build.log 2>&1; code=$?
        tail -40 /work/game-build.log
        [ $code -eq 0 ] || fail "the game build exited $code"
        if [ -n "$OWN" ]; then exe=$GAME_BUILD/$PROGRAM; else exe=$(find "$SA_HOME/" -maxdepth 3 -name sa -type f | head -1); fi
        [ -x "$exe" ] || fail "no game binary"
        pass "the game built from the disc in $(( ($(date +%s) - start) / 60 )) min: $exe ($(wc -c < "$exe") bytes)"
        ;;
    run)
        # starts what was built, in a Debian container with the libraries a computer has, a virtual X display and the software Vulkan
        # (lavapipe): the launcher's pictures, then the game hidden from the test save "outside" (docs/LINUX.md "AppImage"); the proof is
        # "[mapsave] SAVE LOADED" in the game's log. $DISC (disc) and /saves (the private test saves) are mounted read-only.
        L=$src/$APP_LAUNCHER; exe=$SA_HOME/build/sa
        [ -z "$OWN" ] || exe=$GAME_BUILD/$PROGRAM
        [ -x "$exe" ] || [ -n "$OWN" ] || exe=$(find "$SA_HOME/" -maxdepth 3 -name sa -type f | head -1)
        [ -x "$exe" ] || fail "no game binary (run the game step first)"
        # (Ubuntu 24.04 calls ALSA's library libasound2t64)
        { apt-get update && apt-get install -y --no-install-recommends "$(apt-cache show libasound2t64 >/dev/null 2>&1 && echo libasound2t64 || echo libasound2)" xvfb xauth libvulkan1 mesa-vulkan-drivers libx11-6 libxcursor1 libxrandr2 \
            libxkbcommon0 libwayland-client0 libwayland-cursor0 libfreetype6 libfontconfig1 libdbus-1-3 libxext6 libxi6 libxfixes3 \
            libxss1 libxrender1 libdrm2 libgbm1 libudev1 libxcb1 fonts-dejavu-core; } >/work/pkgs-run.log 2>&1 || { tail -5 /work/pkgs-run.log; fail "installing the runtime libraries"; }
        Xvfb :99 -screen 0 1280x720x24 >/work/xvfb.log 2>&1 &
        sleep 3
        export DISPLAY=:99 XDG_RUNTIME_DIR=/tmp/xdg; mkdir -p /tmp/xdg; chmod 700 /tmp/xdg
        PYENV="env -i DISC=$DISC PS2X_NO_SLOT=1 SA_NO_SLOT=1 HOME=/work/home2 DISPLAY=:99 XDG_RUNTIME_DIR=/tmp/xdg SA_HOME=$SA_HOME PATH=$LINK/python/bin:/usr/bin:/bin"
        $PYENV "$L" --self-test 2>&1 | tail -8; $PYENV "$L" --self-test >/dev/null 2>&1 || fail "launcher --self-test"
        pass "launcher --self-test"
        # the launcher's pictures (offscreen, software Vulkan), the checks of tools/launcher_render_check.py
        if [ -f "$src/tools/launcher_render_check.py" ]; then
            $PYENV "$LINK/python/bin/python3" -I "$src/tools/launcher_render_check.py" "$L" --skip-compile >/work/render.log 2>&1; code=$?
            tail -15 /work/render.log
            [ $code -eq 0 ] || fail "launcher_render_check.py (exit $code)"
            pass "launcher pictures (launcher_render_check.py offscreen part)"
        else
            echo "note: this game's source has no launcher_render_check.py: no pictures of the launcher"
        fi
        if [ -n "$OWN" ]; then
            # no test save here: a new game from the disc, hidden; 80 s after its control channel answers it must still run, give a picture
            # and then end by itself with exit code 0
            mkdir -p /work/rundata /work/shots
            cat > /work/rungame.py <<'EOP'
import os, subprocess, sys, time
src, exe, game, disc = sys.argv[1:5]
sys.path.insert(0, os.path.join(src, "tools"))
import gamectl
limit, shot = float(os.environ.get("SA_RUN_LIMIT", "1200")), "/work/shots/game.png"
g = gamectl.HiddenGame(exe, disc, "/work/rundata", 47311, timeout=limit, copy_exe=False, copy_data=False, log="/work/game-run.log", game=game,
                       env={"PS2X_HIDDEN_WINDOW": "1280x720", game.upper() + "_SKIP_MOVIES": "1"})
t0 = time.time()
ok = g.wait(limit)
print("control channel up: %s after %d s" % (ok, time.time() - t0), flush=True)
if ok:
    time.sleep(80)
    ok = g.proc.poll() is None
    if ok:
        print("perf:", g.send("perf", 120.0), flush=True)
        print("screenshot:", g.send("screenshot " + shot, 120.0), flush=True)
        g.send("quit", 120.0)
        try:
            code = g.proc.wait(timeout=120)
        except subprocess.TimeoutExpired:
            code = "none, it did not quit"
        print("exit code: %s after %d s" % (code, time.time() - t0), flush=True)
        ok = code == 0
g.stop()
sys.exit(0 if ok and os.path.isfile(shot) and os.path.getsize(shot) > 5000 else 3)
EOP
            timeout 2400 $PYENV "$LINK/python/bin/python3" -I /work/rungame.py "$src" "$exe" "$APP_ID" "$DISC"; code=$?
            [ $code -eq 0 ] || { tail -30 /work/game-run.log; fail "the game did not run (exit $code; /work/game-run.log)"; }
            pass "a new game ran hidden for 80 s and ended with exit code 0 (software Vulkan, virtual display): /work/shots/game.png"
            continue
        fi
        mkdir -p "$src/internal/test-saves" && cp -r /saves/outside "$src/internal/test-saves/" || fail "no /saves/outside"
        mkdir -p /work/rundata
        cat > /work/rungame.py <<'EOP'
import os, sys, time
src, exe = sys.argv[1:3]
sys.path.insert(0, os.path.join(src, "tools"))
import gamectl
limit = float(os.environ.get("SA_RUN_LIMIT", "5400"))
g = gamectl.HiddenGame(exe, os.environ["DISC"], "/work/rundata", 47311, save="outside", timeout=limit, keep=True, prefix="rungame_",
                       env={"PS2X_HIDDEN_WINDOW": "1280x720"})
print("game started, scratch", g.work, flush=True)
t0 = time.time()
ok = g.wait(limit)
print("control channel up: %s after %d s" % (ok, time.time() - t0), flush=True)
if ok:
    loaded = g.load_save(limit=limit)
    print("load_save returned %s after %d s" % (loaded, time.time() - t0), flush=True)
    try:
        print(g.send("ctx", 120.0), flush=True)
        print(g.send("trainer status", 120.0), flush=True)
    except Exception as e:
        print("channel: %r" % (e,), flush=True)
log = open(g.log_path, errors="replace").read()
print("[mapsave] lines:", [l for l in log.splitlines() if "[mapsave]" in l][:6], flush=True)
open("/work/game-run.log", "w").write(log[-200000:])
g.stop()
sys.exit(0 if "SAVE LOADED" in log else 3)
EOP
        timeout 7000 $PYENV "$LINK/python/bin/python3" -I /work/rungame.py "$src" "$exe"; code=$?
        grep -a -c "SAVE LOADED" /work/game-run.log | sed 's/^/SAVE LOADED lines in the log: /'
        [ $code -eq 0 ] || fail "the game did not report [mapsave] SAVE LOADED (exit $code; /work/game-run.log)"
        pass "the game ran hidden (software Vulkan, virtual display) from the test save and logged [mapsave] SAVE LOADED"
        ;;
    shots)
        # pictures of the launcher's pages, offscreen (software Vulkan), into /work/shots: to look at, not compared. After loads.
        L=$APPDIR/usr/lib/$APP_FOLDER/$APP_LAUNCHER  # the one the image carries; an image without one: the launcher step's
        [ -x "$L" ] || L=$src/$APP_LAUNCHER
        mkdir -p /work/shots
        for screen in ${SA_CHECK_SHOTS:-home sheet:settings}; do
            f=/work/shots/$(echo "$screen" | tr ':' '_').png
            env -i HOME=/work/home2 SA_HOME=$SA_HOME PATH=$LINK/python/bin:/usr/bin:/bin "$L" --screenshot "$f" --screen "$screen" >/work/shots/log.txt 2>&1 \
                || { tail -5 /work/shots/log.txt; fail "$APP_LAUNCHER --screenshot --screen $screen"; }
            [ -s "$f" ] || fail "no picture for $screen"
            pass "picture of $screen: $f ($(wc -c < "$f") bytes)"
        done
        ;;
    update)
        # the launcher's Update inside the image (docs/LAUNCHER.md "Updating from GitHub"), with a server on this computer in
        # GitHub's place (SA_UPDATE_API) and nothing of GitHub: the update's work (tests/update/job_driver.cpp, compiled here with
        # the image's clang) puts a newer source into the data home's copy, tools/update_handoff.py builds the new launcher there
        # with the image's tools, and AppRun then keeps that source and starts that launcher. After the launcher step.
        L=$src/$APP_LAUNCHER  # the launcher step before this one leaves a launcher build to go on from (faster)
        [ ! -e "$src.prev" ] || fail "$src.prev is there: an update ran in this data home before (start from a new --work)"
        "$RUN" --version >/dev/null || fail "AppRun --version"  # the image's source into the data home, as every start does
        if ! command -v curl >/dev/null 2>&1; then  # the update downloads with the computer's curl (SteamOS and Arch have it)
            echo "note: this container has no curl; installed for this step"
            { apt-get update && apt-get install -y --no-install-recommends curl ca-certificates; } >/work/pkgs-curl.log 2>&1 || pacman -Sy --noconfirm --disable-sandbox curl >/work/pkgs-curl.log 2>&1 || fail "installing curl"
        fi
        U=/work/update; rm -rf "$U"; mkdir -p "$U"
        cflags=$("$LINK/python/bin/python3" -I -c "import sys; sys.path.insert(0, '$src/tools'); import toolchain as tc; print(tc.bundled_flags('$LINK'))")
        # shellcheck disable=SC2086
        # the driver is a test, which the image leaves out: tools/appimage_check.py mounts the repository's tests/update at /tests-update
        [ -f /tests-update/job_driver.cpp ] || fail "no /tests-update/job_driver.cpp (tools/appimage_check.py mounts it)"
        "$LINK/llvm/bin/clang++" $cflags -std=c++20 -O1 -fuse-ld=lld -I"$src/src" -I"$src/launcher" /tests-update/job_driver.cpp \
            "$src/launcher/model/tasks_update_job.cpp" "$src/launcher/model/process.cpp" "$src/launcher/model/process_posix.cpp" \
            "$src/src/util/update_apply.cpp" "$src/src/util/update_check.cpp" "$src/src/platform/touch/touch_json.cpp" -o "$U/job_driver" -lpthread \
            || fail "the update's work (job_driver) does not compile with the image's clang"
        pass "the update's work compiled with the image's clang"
        old=$(cat "$src/VERSION")
        "$U/job_driver" --root "$src" --facts | tee "$U/facts.txt"
        grep -q "writable=1" "$U/facts.txt" || fail "the data home's source is not writable"
        # a release one step newer: the image's own source under the new version, served as GitHub's tarball of the tag
        "$LINK/python/bin/python3" -I - "$APPDIR/usr/share/$APP_FOLDER/source" "$U" "$old" > "$U/job.log" 2>&1 <<'EOP' &
import hashlib, http.server, io, json, os, sys, tarfile, threading, time
src, out, old = sys.argv[1:4]
p = [int(x) for x in old.strip().split(".")]
new = "%d.%d.%d" % (p[0], p[1], p[2] + 1)
slug = json.load(open(os.path.join(src, "tools", "games", os.listdir(os.path.join(src, "tools", "games"))[0])))["repository"]  # the image has one game
top = slug.replace("/", "-") + "-1a2b3c4"
buf = io.BytesIO()
with tarfile.open(fileobj=buf, mode="w:gz") as t:
    for d, dirs, names in os.walk(src):
        rel = os.path.relpath(d, src)
        dirs[:] = sorted(x for x in dirs if not (rel == "." and x == "deps"))  # the libraries are kept by the update
        for n in sorted(names):
            path = os.path.join(d, n)
            name = os.path.normpath(os.path.join(top, rel, n))
            if os.path.relpath(path, src) == "VERSION":
                data = (new + "\n").encode()
                info = tarfile.TarInfo(name); info.size = len(data); info.mode = 0o644
                t.addfile(info, io.BytesIO(data))
            elif not os.path.islink(path):
                t.add(path, name)
data = buf.getvalue()
repo = "/repos/" + slug
routes = {repo + "/tarball/v" + new: data}
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = routes.get(self.path)
        self.send_response(200 if body is not None else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.end_headers()
        self.wfile.write(body or b"")
    def log_message(self, *a):
        print("server: " + (a[0] % a[1:]), flush=True)
s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
rel = {"tag_name": "v" + new, "name": "v" + new, "html_url": "https://github.com/" + slug + "/releases/tag/v" + new,
       "draft": False, "prerelease": False, "body": "test\n\nsha256: " + hashlib.sha256(data).hexdigest(), "assets": []}
with open(os.path.join(out, "release.json"), "w") as f:
    json.dump(rel, f)
with open(os.path.join(out, "server.txt"), "w") as f:
    f.write("http://127.0.0.1:%d %s %d\n" % (s.server_address[1], new, len(data)))
threading.Thread(target=s.serve_forever, daemon=True).start()
time.sleep(900)
EOP
        server=$!
        for _ in $(seq 60); do [ -s "$U/server.txt" ] && break; sleep 1; done
        [ -s "$U/server.txt" ] || { kill $server; cat "$U/job.log"; fail "the stand-in for GitHub did not start"; }
        read -r origin new size < "$U/server.txt"
        pass "a stand-in for GitHub at $origin: release v$new, source tarball $size bytes"
        rm -f "$L"  # the launcher step built one here: the update must build its own
        slug=$(sed -n 's/.*"repository": "\([^"]*\)".*/\1/p' "$src"/tools/games/*.json | head -1)  # the driver is no game's launcher
        SA_UPDATE_REPO=$slug SA_UPDATE_API=$origin "$U/job_driver" --root "$src" --tag "v$new" --release-json "$U/release.json" --installed "$old" | tee "$U/apply.txt" | tail -8
        kill $server 2>/dev/null
        grep -q '^OUTCOME .*"ok": *true' "$U/apply.txt" || { cat "$U/job.log"; fail "the update did not apply"; }
        [ "$(cat "$src/VERSION")" = "$new" ] || fail "the data home's source is $(cat "$src/VERSION"), not $new"
        [ -f "$src.prev/.sa-update-journal.json" ] || fail "no previous version kept"
        pass "update $old -> $new applied to $src (the previous source kept in $src.prev)"
        # the hand-off, as the launcher starts it in an image: the new launcher into the source, the image's own as the way back
        start=$(date +%s)
        "$RUN" --tool update_handoff.py --root "$src" --exe "$L" --fallback "$APPDIR/usr/lib/$APP_FOLDER/$APP_LAUNCHER" \
            --note /work/update/note.json --build "$src/$APP_TOOLS/build.py" --no-launch >"$U/handoff.log" 2>&1; code=$?
        tail -6 "$U/handoff.log"
        [ $code -eq 0 ] || { cat /work/update/note.json 2>/dev/null; fail "the hand-off exited $code"; }
        [ -x "$L" ] || fail "the hand-off built no launcher at $L"
        [ "$(cat "$src/VERSION")" = "$new" ] || fail "the hand-off put the old source back"
        pass "the hand-off built the new launcher in $(( $(date +%s) - start )) s: $L"
        # the next start of the image: its older source does not go over the update, and AppRun starts the new launcher
        [ "$("$RUN" --version)" = "$new" ] || fail "AppRun's next start put the image's $old back over $new"
        pass "the next start keeps $new (the image carries $old)"
        target=$(sh -x "$RUN" --home 2>&1 | grep -E '^\+ exec .*'"$APP_LAUNCHER" | head -1)
        case $target in *"$src/$APP_LAUNCHER"*) pass "AppRun starts the updated launcher: $target" ;; *) fail "AppRun starts '$target', not $L" ;; esac
        ;;
    move)
        # the same files under another path (RecompLauncher unpacks to a new folder, the AppImage mounts at a new place)
        [ -d /app2 ] || fail "no /app2 (the driver mounts the image a second time there)"
        APPDIR=/app2 /app2/AppRun --check-deps | tail -1 | grep -q "all build dependencies found" || fail "--check-deps from /app2"
        [ "$(readlink "$LINK")" = "/app2/usr/lib/sa-tools" ] || fail "the link names $(readlink "$LINK")"
        pass "AppRun from /app2: the link now names $(readlink "$LINK")"
        # a real run, not -n: ninja's dry run always shows CMake's glob re-check as "Re-running CMake"
        env -i PATH=/usr/bin:/bin "$LINK/ninja" -C "$BUILD" ps2_recomp 2>&1 | tail -4 | tee /work/ninja_n.txt
        grep -q "no work to do" /work/ninja_n.txt || fail "ninja rebuilds something after the move"
        pass "ninja: no work to do after the move (the build tree only knows the link: nothing was rebuilt)"
        ;;
    esac
done
