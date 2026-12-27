// Compiled shaders of the presenter (shaders/present.hlsl) and the HW GS renderer (shaders/gs_draw.hlsl,
// shaders/gs_util.hlsl) for an RHI backend.
#pragma once

#include "rhi/rhi.h"

namespace render
{
    struct GsShaders
    {
        rhi::ShaderCode drawVS;
        rhi::ShaderCode worldVS;      // native world draws
        rhi::ShaderCode litVS;        // native lit / skinned models
        rhi::ShaderCode worldMeshVS;  // [sa] native world draws from a persistent GPU mesh (vs_world_mesh)
        static constexpr int kSampleModes = 7;
        // [SAMPLE_MODE][dual]: the GS pixel shader built for one way of reading the texture (gs_draw.hlsl; 0: every way,
        // chosen per draw); dual: + the blend factor as the second output (Src1Alpha blending); [android] dual 2: the
        // blend factor in the colour's alpha (SrcAlpha blending, no dual-source blending: gs_hw.cpp toSingleSource)
        rhi::ShaderCode drawPS[kSampleModes][3];
        rhi::ShaderCode quadVS;
        rhi::ShaderCode blitPS;
        rhi::ShaderCode fillColorPS;
        rhi::ShaderCode fillDepthPS;
        rhi::ShaderCode presentVS;    // the window's picture (render/presenter.cpp)
        rhi::ShaderCode presentPS;
        rhi::ShaderCode uiVS;         // Dear ImGui through the RHI (render/ui_renderer.cpp)
        rhi::ShaderCode uiPS;
        // drawPS without the depth output (SHADER_DEPTH=0): the rasterised depth, early depth rejection on
        rhi::ShaderCode drawPSNoDepth[kSampleModes][3];
        rhi::ShaderCode dwBackdropPS; // [gta-recomp] dual world: the other game's picture with a depth (gs_util.hlsl)
        rhi::ShaderCode dwFogSlicePS; // [tone] the background game's far fog as alpha: one slice of it (gs_util.hlsl)
        rhi::ShaderCode dwUnfogPS;    // [tone] the picture with its fog colour taken out where the alpha says fog
        rhi::ShaderCode drawPointVS;  // [android] drawVS with a point size output (Vulkan; empty elsewhere: use drawVS)
        // [sa] motion vectors for a temporal upscaler (docs/UPSCALING.md): the native vertex shaders' motion variants (gs_draw.hlsl
        // vs_*_motion), their pixel shader (alpha test, previous - current position), the camera-only fill and the debug view
        rhi::ShaderCode worldMotionVS;
        rhi::ShaderCode worldMeshMotionVS;
        rhi::ShaderCode litMotionVS;
        rhi::ShaderCode motionPS;
        rhi::ShaderCode motionCameraPS;
        rhi::ShaderCode motionViewPS;
        rhi::ShaderCode depthAlphaPS; // [sa] a depth buffer copied into the picture's alpha (gs_util.hlsl ps_depth_alpha)
        // [sa] SOLID=1: drawPSNoDepth without any discard, for draws that are opaque in every pixel (gs_hw.cpp solidPixels)
        rhi::ShaderCode drawPSSolid[kSampleModes];
        // [sa] smoke and fire at half size (gs_hw.cpp beginHalfEffects)
        rhi::ShaderCode fxDownPS;
        rhi::ShaderCode fxUpPS;
        rhi::ShaderCode greenPalettePS; // [bully] a picture's green through a palette (gs_util.hlsl ps_green_palette)
        rhi::ShaderCode drawPSGrass[2][2]; // [sa] the ground grass: hardware sampler / Gather; dual source / C in the alpha (gs_hw.cpp grassDraw)
    };

    // The backend's shaders (empty for the null backend, which never runs them).
    const GsShaders &gsShaders(rhi::Backend backend);
    // [sa] ... with the vertex shaders that write no clip distances (Vulkan / Metal; the pixel shader clips instead)
    const GsShaders &gsShadersNoClip(rhi::Backend backend);
}
