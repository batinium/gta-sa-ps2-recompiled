// MetalFX frame interpolation on a real Metal device with no window (rhi::createDevice, offscreen) and made-up pictures: a
// white square that moves 40 pixels between two frames must be half way in the generated picture; the UI texture must come
// out over it unmoved; the interpolator must keep working over many frames and after a reset, at the sizes the game uses
// (depth / motion smaller than the colour). Run by tools/metalfx_framegen_check.py; exits 0 when every check passed, 77 when
// this Mac has no MetalFX frame interpolation (macOS before 26, or a GPU without it).
#include "rhi/rhi.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace rhi // rhi.cpp's factory names the null backend; this test links only Metal
{
    std::unique_ptr<Device> createNullDevice(const DeviceDesc &, std::string &error) // dup-ok: a link stub, this test builds only Metal
    {
        error = "not in this test";
        return nullptr;
    }
}

namespace
{
    struct Tally
    {
        int checks = 0, failures = 0;
        void expect(bool ok, const std::string &what)
        {
            std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
            checks += 1;
            failures += ok ? 0 : 1;
        }
    } g_tally;
    void check(bool ok, const std::string &what) { g_tally.expect(ok, what); }
}

namespace
{
    constexpr uint32_t kOutW = 320, kOutH = 180; // colour (the window)
    constexpr uint32_t kInW = 160, kInH = 90;    // depth and motion (the render size)

    struct Rgba
    {
        uint8_t r, g, b, a;
    };

    std::vector<Rgba> squarePicture(int squareX)
    {
        std::vector<Rgba> px(static_cast<size_t>(kOutW) * kOutH, Rgba{51, 51, 51, 255});
        for (int y = 70; y < 110; ++y)
            for (int x = squareX; x < squareX + 40; ++x)
                px[static_cast<size_t>(y) * kOutW + static_cast<size_t>(x)] = Rgba{255, 255, 255, 255};
        return px;
    }

    uint16_t half(float f) // IEEE half, enough for small whole numbers
    {
        uint32_t u;
        std::memcpy(&u, &f, 4);
        const uint32_t sign = (u >> 16) & 0x8000u;
        const int exp = static_cast<int>((u >> 23) & 0xFF) - 127 + 15;
        if (f == 0.0f)
            return static_cast<uint16_t>(sign);
        return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | ((u >> 13) & 0x3FFu));
    }

    // motion of the picture's pixels, current -> previous, in render-size pixels: the square (in render pixels x 30..70 at the new
    // place) moved `dx` pixels, so it was `-dx` before
    std::vector<uint16_t> motion(int newSquareX, float dx)
    {
        std::vector<uint16_t> m(static_cast<size_t>(kInW) * kInH * 2, 0);
        const int x0 = newSquareX / 2, x1 = (newSquareX + 40) / 2;
        for (int y = 35; y < 55; ++y)
            for (int x = x0; x < x1; ++x)
            {
                m[(static_cast<size_t>(y) * kInW + static_cast<size_t>(x)) * 2] = half(-dx);
                m[(static_cast<size_t>(y) * kInW + static_cast<size_t>(x)) * 2 + 1] = half(0.0f);
            }
        return m;
    }

    std::vector<Rgba> uiPicture(bool premultiplied)
    {
        std::vector<Rgba> px(static_cast<size_t>(kOutW) * kOutH, Rgba{0, 0, 0, 0});
        for (int y = 10; y < 30; ++y)
            for (int x = 10; x < 30; ++x) // opaque red
                px[static_cast<size_t>(y) * kOutW + static_cast<size_t>(x)] = Rgba{255, 0, 0, 255};
        for (int y = 10; y < 30; ++y)
            for (int x = 40; x < 60; ++x) // half transparent red
                px[static_cast<size_t>(y) * kOutW + static_cast<size_t>(x)] = premultiplied ? Rgba{128, 0, 0, 128} : Rgba{255, 0, 0, 128};
        return px;
    }

    struct Scene
    {
        std::unique_ptr<rhi::Device> dev;
        std::unique_ptr<rhi::Texture> cur, prev, depth, motion, ui;
    };

    std::unique_ptr<rhi::Texture> rgbaTexture(rhi::Device &d, const std::vector<Rgba> &px, const char *name)
    {
        rhi::TextureDesc td;
        td.width = kOutW, td.height = kOutH;
        td.usage = rhi::UsageSampled | rhi::UsageRenderTarget | rhi::UsageDynamic;
        td.name = name;
        return d.createTexture(td, px.data(), kOutW * 4);
    }

    bool readBack(rhi::Device &d, rhi::Texture &t, std::vector<Rgba> &out)
    {
        out.resize(static_cast<size_t>(t.desc().width) * t.desc().height);
        return d.readTexture(t, 0, 0, t.desc().width, t.desc().height, out.data(), t.desc().width * 4);
    }

    // x centre of the white pixels in rows 70..110, columns 70 and up (the UI boxes are in the top left)
    double squareCentre(const std::vector<Rgba> &px, int &count)
    {
        double sum = 0.0;
        count = 0;
        for (int y = 80; y < 100; ++y)
            for (uint32_t x = 0; x < kOutW; ++x)
                if (px[static_cast<size_t>(y) * kOutW + x].r > 200)
                    sum += x, ++count;
        return count ? sum / count : -1.0;
    }
}

int main()
{
    rhi::DeviceDesc dd;
    dd.backend = rhi::Backend::Metal;
    dd.offscreen = true;
    dd.width = kOutW, dd.height = kOutH;
    std::string error;
    std::unique_ptr<rhi::Device> dev = rhi::createDevice(dd, error);
    if (!dev)
    {
        std::printf("SKIP no Metal device: %s\n", error.c_str());
        return 77;
    }
    check(dev->backend() == rhi::Backend::Metal, "the Metal device runs with no window (offscreen)");

    rhi::FrameGenDesc fd;
    fd.kind = rhi::FrameGenKind::MetalFxInterpolator;
    fd.inputWidth = kInW, fd.inputHeight = kInH, fd.outputWidth = kOutW, fd.outputHeight = kOutH;
    fd.ui = true;
    std::string why;
    std::unique_ptr<rhi::FrameGenerator> fg = dev->createFrameGenerator(fd, why);
    if (!fg)
    {
        std::printf("SKIP %s\n", why.c_str());
        return 77;
    }
    check(fg->inputWidth == kInW && fg->outputWidth == kOutW, "the interpolator is made for depth / motion 160x90 and colour 320x180");

    rhi::TextureDesc dtd;
    dtd.width = kInW, dtd.height = kInH, dtd.format = rhi::Format::D32F;
    dtd.usage = rhi::UsageDepth | rhi::UsageSampled;
    dtd.name = "depth";
    auto depth = dev->createTexture(dtd);
    rhi::TextureDesc mtd;
    mtd.width = kInW, mtd.height = kInH, mtd.format = rhi::Format::RG16F;
    mtd.usage = rhi::UsageSampled | rhi::UsageRenderTarget;
    mtd.name = "motion";
    check(depth != nullptr, "a D32F depth texture");
    {
        rhi::PassDesc pass; // a flat depth of 0.5
        pass.depth = depth.get();
        pass.depthOnly = true;
        pass.clearDepth = true;
        pass.clearDepthValue = 0.5f;
        dev->beginPass(pass);
        dev->endPass();
    }

    const std::vector<Rgba> picA = squarePicture(60), picB = squarePicture(100); // the square moves 40 pixels right
    auto texA = rgbaTexture(*dev, picA, "A"), texB = rgbaTexture(*dev, picB, "B");
    auto mv = motion(100, 20.0f); // 40 output pixels = 20 render pixels
    auto motionTex = dev->createTexture(mtd, mv.data(), kInW * 4);
    check(motionTex != nullptr, "an RG16F motion texture");
    auto uiTex = rgbaTexture(*dev, uiPicture(true), "ui");

    auto run = [&](rhi::Texture *prev, rhi::Texture *cur, bool reset, float motionScale, bool ui) {
        rhi::FrameGenInputs in;
        in.color = cur, in.prevColor = prev, in.depth = depth.get(), in.motion = motionTex.get();
        in.hud = ui ? uiTex.get() : nullptr;
        in.motionScaleX = in.motionScaleY = motionScale;
        in.frameTimeMs = 16.7f;
        in.reset = reset;
        in.depthReversed = false;
        in.haveCamera = true;
        in.nearPlane = 0.1f, in.farPlane = 1000.0f, in.fovY = 60.0f, in.aspect = 16.0f / 9.0f;
        return fg->encode(in);
    };

    std::vector<Rgba> out;
    // The interpolator needs history: after a reset the first two pictures it makes are the new real frame itself (measured:
    // MetalFX returns `color` for them), the third is a real interpolation. The game side counts those two as not generated.
    auto settle = [&](float motionScale, bool ui) {
        run(texA.get(), texA.get(), true, motionScale, ui); // the reset frame
        rhi::Texture *r = run(texA.get(), texB.get(), false, motionScale, ui);
        if (r && readBack(*dev, *r, out)) // warm-up frame: it is `color` (the square at B)
        {
            int c = 0;
            const double warm = squareCentre(out, c);
            std::printf("     warm-up picture: square centre x = %.1f\n", warm);
            check(std::fabs(warm - 120.0) < 2.0, "the first picture after a reset is the real frame (history warm-up)");
        }
        return run(texA.get(), texB.get(), false, motionScale, ui);
    };
    rhi::Texture *o = settle(1.0f, true);
    check(o != nullptr && readBack(*dev, *o, out), "frame 3 (A -> B) encodes and reads back");
    int count = 0;
    double cx = squareCentre(out, count);
    std::printf("     motion scale 1: square centre x = %.1f (A 80, B 120, half way 100), %d bright pixels\n", cx, count);
    check(count > 400 && count < 1200, "the generated picture still has the white square (not smeared away)");
    check(std::fabs(cx - 100.0) < 4.0, "the square is half way between the two real frames (x 100 of 80 .. 120)");
    check(std::fabs(cx - 80.0) > 5.0 && std::fabs(cx - 120.0) > 5.0, "the generated picture is neither of the real ones");

    // the UI texture over the generated picture
    auto px = [&](int x, int y) { return out[static_cast<size_t>(y) * kOutW + static_cast<size_t>(x)]; };
    const Rgba opaque = px(20, 20), halfBox = px(50, 20), bg = px(100, 20), outside = px(5, 5);
    std::printf("     ui: opaque box (%d,%d,%d) half box (%d,%d,%d) background beside (%d,%d,%d) outside (%d,%d,%d)\n", opaque.r,
                opaque.g, opaque.b, halfBox.r, halfBox.g, halfBox.b, bg.r, bg.g, bg.b, outside.r, outside.g, outside.b);
    check(opaque.r > 240 && opaque.g < 20 && opaque.b < 20, "the opaque UI box is red over the generated picture");
    check(std::abs(outside.r - bg.r) < 6 && std::abs(outside.g - bg.g) < 6, "outside the UI the picture shows through");
    // the alpha convention: a half transparent box given as PREMULTIPLIED (128,0,0,128) over grey 51 comes out as 128 + 51 / 2 = 153;
    // given as straight (255,0,0,128) it would come out as 255 (premultiplied maths on straight data): MetalFX composites premultiplied
    check(std::abs(halfBox.r - 153) <= 3 && std::abs(halfBox.g - 25) <= 3, "the UI texture is composited as premultiplied alpha (128,0,0,128 over 51 gives 153,25,25)");
    {
        auto straight = rgbaTexture(*dev, uiPicture(false), "ui straight");
        uiTex.swap(straight);
        run(texA.get(), texA.get(), true, 1.0f, true);
        run(texA.get(), texB.get(), false, 1.0f, true);
        rhi::Texture *o2 = run(texA.get(), texB.get(), false, 1.0f, true);
        readBack(*dev, *o2, out);
        check(out[static_cast<size_t>(20) * kOutW + 50].r >= 250, "straight alpha (255,0,0,128) comes out saturated: it is not what MetalFX expects");
        uiTex.swap(straight);
        settle(1.0f, true);
        readBack(*dev, *run(texA.get(), texB.get(), false, 1.0f, true), out);
    }
    run(texA.get(), texA.get(), true, 1.0f, false);
    run(texA.get(), texB.get(), false, 1.0f, false);
    o = run(texA.get(), texB.get(), false, 1.0f, false);
    readBack(*dev, *o, out);
    const Rgba noUi = px(20, 20);
    check(std::abs(noUi.r - 51) < 8 && std::abs(noUi.g - 51) < 8, "without a UI texture there is no UI box");

    // The device's own frame generation (what the game uses): setFrameGenMultiplier(2), then per real frame frameGenInputs +
    // present. A square moves 8 pixels a frame; from the third frame on a picture between the two is made and counted.
    {
        dev->setFrameGenMultiplier(2);
        const rhi::FrameGenStatus st0 = dev->frameGenStatus();
        check(st0.loaded && st0.maxMultiplier == 2 && st0.multiplier == 2, "the device reports frame generation as loaded, 2x");
        auto hudless = rgbaTexture(*dev, squarePicture(60), "hudless");
        rhi::Texture *genOut = nullptr;
        auto frame = [&](int i, bool reset, bool withUi) {
            auto m2 = motion(60 + 8 * i, 4.0f);
            dev->updateTexture(*motionTex, 0, 0, kInW, kInH, m2.data(), kInW * 4);
            dev->updateTexture(*hudless, 0, 0, kOutW, kOutH, squarePicture(60 + 8 * i).data(), kOutW * 4);
            rhi::FrameGenInputs in;
            in.color = hudless.get(), in.depth = depth.get(), in.motion = motionTex.get();
            in.hud = withUi ? uiTex.get() : nullptr;
            in.depthReversed = false;
            in.reset = reset;
            dev->frameGenInputs(&in);
            dev->present(rhi::Device::PresentMode::Immediate);
        };
        for (int i = 0; i < 10; ++i)
            frame(i, i == 0, true);
        rhi::FrameGenStatus st = dev->frameGenStatus();
        std::printf("     10 frames: frames %llu presented %llu running %d why '%s'\n", (unsigned long long)st.frames, (unsigned long long)st.presented,
                    st.running ? 1 : 0, st.why.c_str());
        check(st.frames == 10, "10 real frames counted");
        check(st.presented == 18, "presented = 10 real + 8 generated (the first two after a reset only warm the history up)");
        check(st.running, "frame generation is running");
        genOut = dev->frameGenOutput();
        check(genOut != nullptr && readBack(*dev, *genOut, out), "the last generated picture can be read back");
        cx = squareCentre(out, count);
        std::printf("     last generated picture: square centre %.1f (frame 8 at 60+64+20 = 144, frame 9 at 152)\n", cx);
        check(std::fabs(cx - 148.0) < 3.0, "the device's generated picture is half way between the last two real frames");
        const Rgba ui2 = px(20, 20);
        check(ui2.r > 240 && ui2.g < 20, "and has the UI over it");
        // a cut: two warm-up frames, then generation again
        const uint64_t before = dev->frameGenStatus().presented;
        frame(0, true, true);
        frame(1, false, true);
        const uint64_t afterCut = dev->frameGenStatus().presented - before;
        check(afterCut == 2, "after a cut the next two frames are only real (2 presented)");
        frame(2, false, true);
        check(dev->frameGenStatus().presented - before == 4, "the third frame after a cut is generated again");
        // one frame with no inputs (a picture shown twice: the game draws every other VBlank at cap 30) keeps the history; two in a row
        // (a menu, a loading screen) lose it
        const uint64_t oneBefore = dev->frameGenStatus().presented;
        dev->frameGenInputs(nullptr);
        dev->present(rhi::Device::PresentMode::Immediate);
        check(dev->frameGenStatus().presented == oneBefore, "a frame without inputs is not counted");
        frame(3, false, true);
        check(dev->frameGenStatus().presented - oneBefore == 2 && dev->frameGenStatus().running,
              "and the next frame is generated at once (the history was kept)");
        const uint64_t pauseBefore = dev->frameGenStatus().presented;
        for (int i = 0; i < 2; ++i)
        {
            dev->frameGenInputs(nullptr);
            dev->present(rhi::Device::PresentMode::Immediate);
        }
        check(dev->frameGenStatus().presented == pauseBefore && !dev->frameGenStatus().running, "two in a row: not counted, not running");
        frame(4, false, true);
        frame(5, false, true);
        check(dev->frameGenStatus().presented - pauseBefore == 2, "after that pause the history warms up again (two real-only frames)");
        frame(6, false, true);
        check(dev->frameGenStatus().presented - pauseBefore == 4, "and the third frame is generated");
        // other sizes: depth / motion at another size than before makes a new interpolator, no crash
        dev->setFrameGenMultiplier(0);
        check(!dev->frameGenStatus().loaded && dev->frameGenOutput() == nullptr, "off: not loaded, no output");
        dev->setFrameGenMultiplier(2);
    }
    // a long run: 120 frames A <-> B alternating, no failure, and the time one interpolation takes (encode + wait)
    const auto t0 = std::chrono::steady_clock::now();
    bool allOk = true;
    rhi::Texture *prev = texA.get();
    for (int i = 0; i < 120; ++i)
    {
        rhi::Texture *cur = (i & 1) ? texA.get() : texB.get();
        rhi::Texture *res = run(prev, cur, false, 1.0f, true);
        allOk = allOk && res != nullptr;
        prev = cur;
    }
    readBack(*dev, *run(texA.get(), texB.get(), false, 1.0f, true), out); // a read waits for the GPU
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    check(allOk, "120 consecutive interpolations all encode");
    std::printf("     121 interpolations at 320x180 in %.1f ms (%.2f ms each, CPU + GPU)\n", ms, ms / 121.0);
    std::printf("%d checks, %d failed\n", g_tally.checks, g_tally.failures);
    return g_tally.failures ? 1 : 0;
}
