// [sa] Upscaling of the game's picture to the window (docs/UPSCALING.md). The presenter (render/presenter.cpp) shows the
// renderer's picture scaled into the window; with an upscaler on, a picture smaller than its place in the window goes through
// it first: FSR 1-style EASU + RCAS (shaders/upscale.hlsl, any RHI backend) or the backend's own (Metal: MetalFX, through
// rhi::Device::createUpscaler). Off (the default): bilinear as before, nothing here runs. The Dear ImGui menus are drawn
// after, at the window's resolution; the game's HUD is part of the picture (the GS renderer draws it into the frame).
#pragma once

#include "rhi/rhi.h"

#include <string>

namespace render::upscale
{
    struct Shaders
    {
        rhi::ShaderCode vs;
        rhi::ShaderCode easuPS;
        rhi::ShaderCode rcasPS;
        rhi::ShaderCode hudPS; // [sa] P3: the HUD over the upscaled HUD-less picture (SA_STREAMLINE builds only; else empty)
    };
    const Shaders &shaders(rhi::Backend backend); // upscale_shaders.cpp; empty for the null backend

    // The chosen upscaler (the Image > Clarity "Upscaler" row, SA_UPSCALE), its sharpening 0..1 (SA_UPSCALE_SHARP) and the GPU
    // timing of its passes (`upscale time 1`, SA_UPSCALE_TIMING=1; splits the frame's command buffer). Any thread.
    void setKind(rhi::UpscalerKind kind);
    rhi::UpscalerKind kind();
    void setSharpness(float sharpness);
    float sharpness();
    void setTiming(bool on);

    // [sa] A temporal kind's inputs (rhi/upscale.h: depth, motion, jitter, reset) for `picture` about to be upscaled `scale`
    // times (output / input height), filled into `in` by the game (game/sa_upscale.cpp: the GS renderer's gsHwMotionFrame).
    // `serial` changes with every new picture. False: none for this picture (a 2D frame): it is upscaled by FSR 1 instead.
    using MotionSource = bool (*)(const rhi::Texture *picture, float scale, rhi::UpscaleInputs &in, uint64_t &serial);
    void setMotionSource(MotionSource source);
    // [sa] Frame generation check (docs/UPSCALING.md "Frame generation"): with a temporal kind running in the window, 1 = each
    // shown picture is MetalFX's interpolation between the previous result and this one (the backend's FrameGenerator) instead
    // of the result itself - the generator's inputs checked on real frames; no extra frames are presented yet. 0 = off.
    void setFrameGenCheck(int mode);
    int frameGenCheck();

    // What the target pass draws: `texture` (outputWidth x outputHeight) at 1:1, through the sharpening pass when `sharpen`.
    struct Prepared
    {
        rhi::Texture *texture = nullptr;
        int width = 0, height = 0;
        bool sharpen = false;
        int slot = 0;
        // [sa] P3: `texture` is the upscaled HUD-less picture; `hud` (the picture with its HUD, hudW x hudH used) and `hudless`
        // (the same before the HUD) make the HUD pass draw() puts over it. skipHud: draw() leaves it out (drawHud() alone later)
        rhi::Texture *hud = nullptr, *hudless = nullptr;
        int hudW = 0, hudH = 0;
        bool skipHud = false;
    };
    // Main thread, before the target's pass begins: when an upscaler is on and the picture's used region (srcWidth x srcHeight
    // of `source`) is shown larger than it is (outWidth x outHeight, the place it gets in the target), runs the upscale's
    // first stage into a texture of that size. `slot`: 0 the window, 1 the captures (each keeps its own textures). False:
    // nothing ran, the caller draws the picture as before.
    bool prepare(rhi::Device &device, rhi::Texture &source, int srcWidth, int srcHeight, int outWidth, int outHeight, int slot,
                 Prepared &out);
    // Inside the target's pass (targetWidth x targetHeight): `p` drawn with its top-left at pixel (x, y).
    void draw(rhi::Device &device, const Prepared &p, int x, int y, int targetWidth, int targetHeight);
    // [sa] P3: only the HUD pass of `p` (nothing when it has none), inside the target's pass
    void drawHud(rhi::Device &device, const Prepared &p, int x, int y, int targetWidth, int targetHeight);
    // [sa] P3: this frame's inputs for frame generation (depth, motion, jitter, camera) from the window's temporal run, or with
    // setFrameGenInputs(true) also from the motion source for FSR 1 / no upscaler; false: none this frame (no 3D picture)
    bool frameGenInputs(rhi::FrameGenInputs &out);
    // [sa] DLSS frame generation wants depth / motion whatever the upscaler (FSR 1 then enlarges the HUD-less picture and the
    // HUD is drawn after it, as with DLSS). Main thread.
    void setFrameGenInputs(bool on);
    // [sa] No upscale ran for the window this frame (Off, or a picture shown at its size): frame generation's inputs of
    // `source` (srcWidth x srcHeight used, shown outWidth x outHeight) taken from the motion source. True: frameGenInputs has
    // them, and `hud` describes the HUD pass for the UI tag (hud / hudless / sizes; no texture), hud.hudless null when the
    // GS renderer handed no HUD-less copy over
    bool frameGenPlain(rhi::Device &device, rhi::Texture &source, int srcWidth, int srcHeight, int outWidth, int outHeight, Prepared &hud);
    void shutdown(); // before the device goes

    // One line for the `upscale` control command: the kind asked for and the one running, sizes, scale, GPU ms when timed,
    // `extra` (" key=value ..."), and last `why=<text to the end of the line>` when the kind asked for could not be made.
    std::string report(const std::string &extra = {});
    // [sa] Why `kind` could not be made the last time it was asked for (the backend's why=); empty when it ran or was not tried.
    std::string whyNot(rhi::UpscalerKind kind);
}
