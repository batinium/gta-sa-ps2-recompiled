// GS primitive drawing for the HW GS renderer (gs_hw.cpp): HLSL port of its former GLSL shaders.
// Render targets hold PS2 rows top-down (texture row = PS2 row); colours and alpha are 0..255 values / 255.
// DUAL_SOURCE=1 also outputs the blend factor C as the second colour (Src1Alpha blending).
// [android] DUAL_SOURCE=2: C in the colour's alpha instead (SrcAlpha blending, for GPUs without dual-source blending: Arm
// Mali; the alpha channel's blend scales it back to As, gs_hw.cpp toSingleSource). 0 and 1 are unchanged by it.
// SAMPLE_MODE: the pixel shader built for one way of reading the texture, picked per draw by gs_hw.cpp (drawSampleMode):
// only that path's code, so fewer registers and no branches between paths (upstream performance notes). The same code as the
// per-draw choice below, so the same pixels.
//   0 every way, chosen per draw from the constants (PS2X_HW_SPECIALISE=0; PS2X_HW_GATHER=verify)
//   1 no texture   2 nearest (fetchTexel)   3 the GS's bilinear by four loads   4 the hardware sampler (anisotropic option)
//   5 the GS's bilinear by Gather   6 a render target read 1:1 at full resolution (sampleRtFull)
#ifndef SAMPLE_MODE
#define SAMPLE_MODE 0
#endif
// SHADER_DEPTH: 1 the pixel shader writes the GS depth (SV_Depth), 0 the rasterised depth is used - the same value
// (both the vertex depth interpolated linearly in screen space) and early depth rejection stays on (PERFORMANCE.md 26)
// [sa] NO_CLIP_DISTANCE=1 (Vulkan / Metal vertex shaders): no SV_ClipDistance output, for GPUs without clip distances (Arm
// Mali). The clip planes then go out as the clipv varying and the pixel shader discards behind them. The other vertex
// shaders write clipv = 1 (never discards) and clip in hardware as before. The approach of the author's GTA Stories port.
// D3D11 always has clip distances: no clipv there, and the switch changes nothing.
#ifndef NO_CLIP_DISTANCE
#define NO_CLIP_DISTANCE 0
#endif
#ifndef SHADER_DEPTH
#define SHADER_DEPTH 1
#endif
// [sa] SOLID=1: for a draw whose every pixel is opaque and passes the alpha test (gs_hw.cpp solidPixels): no discard anywhere in
// the shader, so a tile-based GPU (Apple) shades only the nearest of the surfaces over a pixel. Only with hardware clip distances.
#ifndef SOLID
#define SOLID 0
#endif

cbuffer Draw : register(b0)
{
    float4 targetRtFix;    // target size (PS2 pixels), render-target texel scale x (y: rtOrigin.w), FIX
    int4 tmeTfxTccFst;
    int4 linearIipFgeAte;
    int4 atstArefAfailRt;  // ATST, AREF, pass (0: alpha-test passing pixels, 1: failing ones), texture is a render target
    int4 texSizeWrap;      // texture w, h, WMS, WMT
    int4 region;           // MINU, MAXU, MINV, MAXV
    float4 rtOrigin;       // xy: texture origin inside the render target (PS2 pixels); z: pixel-centre offset (0.5: the
                           // GS samples pixel X at X, D3D at X + 0.5 - geometry moves by z to sample where the GS does);
                           // w: render-target texel scale y
    int4 blendCPremul;     // C (0 As, 1 Ad, 2 FIX), premultiply (0 none, 1 rgb *= C, 2 rgb *= 1 + C, 3 rgb = C, 4 rgb *= C / (1 + C))
    float4 fogColor;       // rgb 0..255
    float4 filterSize;     // a filtered read (atstArefAfailRt.w == 3, sampleRtFiltered): xy the footprint of one target
                           // PS2 pixel in source texels (the tent's half-width), zw the source's size in texels (clamp)
    float4 filterDest;     // a filtered read: xy the target's own scale (target pixels per PS2 pixel)
    int4 dstFormat;        // [sa] 16-bit frame write: x 0 none, 1 GS dither + 5-bit truncation, 2 its mean over the dither
                           // matrix, 3 truncation only (no DTHE); y, z: DIMX bits 0-31, 32-63
    float4 dstScale;       // [sa] xy: target pixels per PS2 pixel (the dither matrix is per PS2 pixel); z: the hardware sampler's LOD bias (TEX1)
    float4 jitter;         // [sa] xy: the frame's sub-pixel jitter in NDC for a temporal upscaler (docs/UPSCALING.md; 0 = none)
};


struct VSIn
{
    float3 pos : POSITION;  // PS2 pixels; depth 0..1
    float3 stq : TEXCOORD0; // STQ, or U/V texels with q = 1 (FST)
    float4 col : COLOR0;
    float fog : TEXCOORD1;  // 0..1 (1 = no fog)
};

// The point size output: Vulkan's, and Metal's vertex stage only (tools/hlsl_msl.py)
// [android] Vulkan: only in the point vertex shader (-D SA_POINT_VARIANT=1; gs_hw.cpp uses it for point draws). With a
// PointSize output the stock Adreno 840 driver (Vulkan 1.4.295) refuses every pipeline built from the vertex shader
// (vkCreateGraphicsPipelines VK_ERROR_UNKNOWN: a black picture; found on the Stories port, 2026-11-22); Turnip and the
// other drivers accept it either way.
#if SA_SPIRV && !SA_MSL
#ifdef SA_POINT_VARIANT
#define SA_POINT_SIZE 1
#else
#define SA_POINT_SIZE 0
#endif
#elif SA_SPIRV && SA_MSL_VERTEX
#define SA_POINT_SIZE 1
#else
#define SA_POINT_SIZE 0
#endif

struct VSOut
{
    float4 pos : SV_Position;
    noperspective float3 stq : TEXCOORD0;
    noperspective float4 col : COLOR0;
    nointerpolation float4 colFlat : COLOR1; // the recorder gives flat primitives one colour on every vertex
    noperspective float fog : TEXCOORD1;
    noperspective float depth : TEXCOORD2;
#if SA_SPIRV
    float2 clipv : TEXCOORD3; // [sa] the clip planes for the pixel shader's discard (NO_CLIP_DISTANCE); 1 otherwise
#endif
#if !(SA_SPIRV && NO_CLIP_DISTANCE)
    float2 clip : SV_ClipDistance0; // native draws: the PS2 clip test's near / far planes
#endif
#if SA_POINT_SIZE
    // Vulkan and Metal points need one (D3D11's are always 1 pixel). Metal: the vertex stage's output only - a pixel
    // shader input the vertex shader doesn't write ([[point_size]] is not a varying) fails the pipeline
    [[vk::builtin("PointSize")]] float psize : PSIZE;
#endif
};

// [sa] The pixel shader's input: VSOut without the clip distances (a fragment shader that reads them needs the clip
// distance feature too) and the point size. D3D11 takes VSOut as before.
#if SA_SPIRV
struct PSIn
{
    float4 pos : SV_Position;
    noperspective float3 stq : TEXCOORD0;
    noperspective float4 col : COLOR0;
    nointerpolation float4 colFlat : COLOR1;
    noperspective float fog : TEXCOORD1;
    noperspective float depth : TEXCOORD2;
    float2 clipv : TEXCOORD3;
};
#else
#define PSIn VSOut
#endif

// [sa] the clip planes (>= 0 inside): clip distances, or the clipv varying without them
void setClip(inout VSOut o, float2 c)
{
#if SA_SPIRV && NO_CLIP_DISTANCE
    o.clipv = c;
#else
    o.clip = c;
#if SA_SPIRV
    o.clipv = float2(1.0, 1.0);
#endif
#endif
}

VSOut vs_main(VSIn i)
{
    VSOut o;
    const float2 p = (i.pos.xy + rtOrigin.z) / targetRtFix.xy;
    const float z = saturate(i.pos.z + filterDest.z); // [sa] SA_SHADOW_ZBIAS: a Z offset (0 otherwise)
    o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, z, 1.0);
    o.pos.xy += jitter.xy; // [sa] temporal upscaler (3D draws into the frame only; 0 otherwise)
    o.depth = z;
    o.stq = i.stq;
    o.col = i.col;
    o.colFlat = i.col;
    o.fog = i.fog;
    setClip(o, float2(1.0, 1.0));
#if SA_POINT_SIZE
    o.psize = 1.0;
#endif
    return o;
}

// Native draws (packet-level HLE, docs/NATIVE_RENDERER.md stage 4+): the VU1 work on the GPU. One constant block
// for every kind; nat[31] = GS XYOFFSET in pixels (xy), Z format scale (z), filled by the renderer.
cbuffer Native : register(b1)
{
    float4 nat[32];
};
// NativeWorld: 0-3 GS window matrix rows (scale / offset folded in, VU data 28-31, 42, 43), 4-6 texture matrix rows * 1/255
//   (44-46), 7-9 prelit colour scale / offset / clamp (0x9c-0x9e), 10 fog (x on, y bias, z scale per w; 53),
//   11-14 clip-test matrix rows, folded (24-27)
// NativeLit: 0-3 GS window matrix (28-31), 4-6 texture matrix * 1/255, 7 fog, 8-11 clip-test matrix (24-27),
//   12-14 light direction rows (lanes = lights), 15-18 light colours * material, 19 ambient * material, 20 clamp,
//   21.x material alpha, 22-24 [sa] texture matrix rows applied to the normal (environment map; zero = none),
//   25-28 [sa] PCLOOK pass (nativeLit; zero = none)

// XYZF2 / STQ / clip planes from the GS window position S and the clip-test position C (shared by the native kinds)
void nativePosition(float4 S, float4 C, float3 st, inout VSOut o)
{
    // [sa] SA_NATIVE_WORLD_CLIPFIX (nat[31].w = 1, default): a vertex at or behind the near plane (S.w < 0.1: only in the mode&2 clip
    // batches, whose triangles the GPU clips) keeps its EXACT clip-space z (pos.z = S.z * zscale, no per-vertex clamp / truncation of
    // the ratio): the GPU interpolates pos.z / pos.w in clip space at the clipped vertices, so a clamped or truncated ratio
    // there gave the near part of a floor a depth that was too far (the lawn below won: "floor cut, shadow gone")
    // [sa] DEPTHPOP (nat[31].w = 2, SA_NATIVE_WORLD_ZOVER): also a vertex in front of it whose depth is past the Z format's
    // maximum. The clip loops' near plane is w = 0.3 (d1021 / d1022), where Z reaches Zmax; a vertex at 0.1 <= w < 0.3 had its
    // depth clamped to Zmax per vertex, so the GPU's clipped vertex at w = 0.3 and the whole near part of a big wall / ground
    // triangle got a depth too far, and what lies behind it (the pavement on the other side of a wall) won the depth test at
    // some camera angles. The rasteriser clamps per pixel instead (depthClip off for the native draws), as the VU clip does
    const bool behind = nat[31].w > 0.5 && S.w < 0.1;
    // [sa] W0FIX (nat[31].w has a fraction, SA_NATIVE_W0FIX): a vertex ON the plane through the eye (|S.w| < 1e-6) was divided by
    // +1e-6 whatever the sign of its w, so one just behind it came out on the opposite side of the picture and its triangles
    // covered the whole view for one frame (a car's wheel beside the camera: 11000 vertices across that plane every frame). The
    // divisor keeps the sign, and the clip-space position below is the undivided one
    const bool w0fix = frac(nat[31].w) > 0.1;
    const float tiny = w0fix && S.w < 0.0 ? -1e-6 : 1e-6;
    const float q = 1.0 / (behind && abs(S.w) < 1e-6 ? tiny : S.w);
    const float3 s = S.xyz * q;
    const bool nearV = behind || (nat[31].w > 1.5 && s.z * nat[31].z > 1.0);
    // XYZF2 from FTOI4: X / Y in 12.4 fixed point, Z the integer part
    const float2 xy = trunc(s.xy * 16.0) / 16.0 - nat[31].xy;
    const float z = floor(trunc(s.z * 16.0) / 16.0);
    const float depth = nearV ? s.z * nat[31].z : min(z * nat[31].z, 1.0);
    const float2 p = (xy + rtOrigin.z) / targetRtFix.xy;
    o.pos = float4((p.x * 2.0 - 1.0) * S.w, (1.0 - p.y * 2.0) * S.w, nearV ? S.z * nat[31].z : depth * S.w, S.w);
    [flatten] if (behind && w0fix)
    {
        const float2 c = (S.xy + (rtOrigin.z - nat[31].xy) * S.w) / targetRtFix.xy; // p * S.w without the division
        o.pos.xy = float2(c.x * 2.0 - S.w, S.w - c.y * 2.0);
    }
    o.pos.xy += jitter.xy * S.w; // [sa] temporal upscaler (0 otherwise)
    o.depth = depth;
    setClip(o, float2(C.z + C.w, C.w - C.z)); // the PS2 clip test's near / far planes
    o.stq = st * q;
#if SA_POINT_SIZE
    o.psize = 1.0;
#endif
}

float nativeFog(float4 fog, float w)
{
    float f = 0.0;
    if (fog.x > 0.5)
        f = clamp(fog.z * w + fog.y, 0.0, 255.0);
    return floor(trunc(f * 16.0) / 16.0) / 255.0;
}

// [sa] issue #39: the batches of the clip loop (their clip rows are not the plain (0, 0, 0, 1)) have triangles with a corner behind
// the camera. Such a corner lands on the other side of the picture, so a colour blended across the picture ran the wrong way
// there: the walls beside the camera went black or too bright, the wider the picture the more. Colour and fog go out divided by
// w, as the texture coordinates do, and the pixel shader takes the w out again. Its mark is colFlat.x - 2 (a colour is never < 0)
void clippedColour(inout VSOut o)
{
    if (o.stq.z != 0.0 && (any(nat[11] != 0.0) || any(nat[12] != 0.0) || any(nat[13] != 0.0)))
    {
        o.col *= o.stq.z; // 1 / w: the world's third texture coordinate is 1
        o.fog *= o.stq.z;
        o.colFlat.x -= 2.0;
    }
}

struct WorldIn
{
    float3 pos : POSITION;  // VU ITOF0 of the unpacked V3-16 position
    float3 uv : TEXCOORD0;  // ITOF0 of the V2-8 texture coordinate qword (x, y, z lanes)
    uint col : COLOR0;      // the V4-5 colour's expanded bytes
    uint nightCol : COLOR1; // [bully] a host model's colour by night (core/models/swap.h), mixed in by nat[15].x; else not used
};

// Prelit world (VU1 0x0030 with stages 0x0da / 0x4e0 / 0x2b6): see (upstream notes, not kept)
VSOut nativeWorld(WorldIn i)
{
    VSOut o = (VSOut)0;
    const float4 S = nat[0] * i.pos.x + nat[1] * i.pos.y + nat[2] * i.pos.z + nat[3];
    const float4 C = nat[11] * i.pos.x + nat[12] * i.pos.y + nat[13] * i.pos.z + nat[14];
    nativePosition(S, C, nat[4].xyz * i.uv.x + nat[5].xyz * i.uv.y + nat[6].xyz * i.uv.z, o);
    float4 c = float4(i.col & 0xFF, (i.col >> 8) & 0xFF, (i.col >> 16) & 0xFF, i.col >> 24);
    [flatten] if (nat[15].x > 0.0) // [bully] 0 for every other draw of this kind
        c.rgb += (float3(i.nightCol & 0xFF, (i.nightCol >> 8) & 0xFF, (i.nightCol >> 16) & 0xFF) - c.rgb) * nat[15].x;
    o.col = trunc(min(nat[8] + nat[7] * c, nat[9])) / 255.0;
    o.colFlat = o.col;
    o.fog = nativeFog(nat[10], S.w);
    return o;
}
VSOut vs_world(WorldIn i) { VSOut o = nativeWorld(i); clippedColour(o); return o; } // [sa] the body is shared with the motion variant below (an entry point cannot be called)

// [sa] Prelit world from a PERSISTENT GPU mesh (SA_WORLD_GPU_MESH, sa_hle_world.cpp / gs_hw.cpp worldMesh): the triangle list of
// one VU1 batch (static ADC drops applied once when the mesh is made), uploaded once. The day / night blend (d806: night +
// (day - night) * factor per lane, clamped, truncated to a byte) and the back-face pass (0x770: det of the homogeneous
// (x, y, w) of each strip triangle) run here. det = dot(Q, P) with Q from the window matrix (per draw) and P the triangle's
// plane vector (per mesh, in the vertex), so every vertex of a triangle decides the same and a culled triangle collapses.
//   nat[15] = (day / night factor for rgb, .., alpha), nat[16] = Q, nat[17].x = 1: cull
struct WorldMeshIn
{
    float3 pos : POSITION;  // ITOF0 / 128 of the VU position
    float2 uv : TEXCOORD0;  // ITOF0 / 4096
    uint dayCol : COLOR0;   // the day prelit colour bytes
    uint nightCol : COLOR1; // the night prelit colour bytes
    float4 plane : TEXCOORD1;
};

VSOut nativeWorldMesh(WorldMeshIn i)
{
    VSOut o = (VSOut)0;
    if (nat[17].x > 0.5 && dot(nat[16], i.plane) > 0.0)
    {
        o.pos = float4(2.0, 2.0, 2.0, 1.0); // a back face: the same point at all three vertices, outside the clip volume
        setClip(o, float2(-1.0, -1.0));
        return o;
    }
    const float4 S = nat[0] * i.pos.x + nat[1] * i.pos.y + nat[2] * i.pos.z + nat[3];
    const float4 C = nat[11] * i.pos.x + nat[12] * i.pos.y + nat[13] * i.pos.z + nat[14];
    nativePosition(S, C, nat[4].xyz * i.uv.x + nat[5].xyz * i.uv.y + nat[6].xyz, o);
    const float4 day = float4(i.dayCol & 0xFF, (i.dayCol >> 8) & 0xFF, (i.dayCol >> 16) & 0xFF, i.dayCol >> 24);
    const float4 night = float4(i.nightCol & 0xFF, (i.nightCol >> 8) & 0xFF, (i.nightCol >> 16) & 0xFF, i.nightCol >> 24);
    const float4 c = trunc(clamp(night + (day - night) * nat[15], 0.0, 255.0));
    o.col = trunc(min(nat[8] + nat[7] * c, nat[9])) / 255.0;
    o.colFlat = o.col;
    o.fog = nativeFog(nat[10], S.w);
    return o;
}
VSOut vs_world_mesh(WorldMeshIn i) { VSOut o = nativeWorldMesh(i); clippedColour(o); return o; } // [sa] the body is shared with the motion variant below (an entry point cannot be called)

struct LitIn
{
    float3 pos : POSITION;   // skinned position (the VU's stage 0x5a5 output)
    float3 uv : TEXCOORD0;   // ITOF0 of the V2-8 texture coordinate qword
    float3 nrm : NORMAL;     // skinned normal
};

// Lit / skinned models (VU1 0x0030 with stages 0x5a5 / 0x0da / 0x4ff / 0x2b6): see (upstream notes, not kept)
VSOut nativeLit(LitIn i)
{
    VSOut o = (VSOut)0;
    const float4 S = nat[0] * i.pos.x + nat[1] * i.pos.y + nat[2] * i.pos.z + nat[3];
    const float4 C = nat[8] * i.pos.x + nat[9] * i.pos.y + nat[10] * i.pos.z + nat[11];
    // [sa] 22-24: texture coordinates from the normal too (the host drawer's environment-map pass; zero otherwise)
    nativePosition(S, C, nat[4].xyz * i.uv.x + nat[5].xyz * i.uv.y + nat[6].xyz * i.uv.z +
                             nat[22].xyz * i.nrm.x + nat[23].xyz * i.nrm.y + nat[24].xyz * i.nrm.z, o);
    const float4 d = max(nat[12] * i.nrm.x + nat[13] * i.nrm.y + nat[14] * i.nrm.z, 0.0);
    const float4 c = trunc(min(nat[20], nat[15] * d.x + nat[16] * d.y + nat[17] * d.z + nat[18] * d.w + nat[19]));
    o.col = float4(c.rgb, nat[21].x) / 255.0;
    o.fog = nativeFog(nat[7], S.w);
    // [sa] PCLOOK (nat[25].x: 1 env pass, 2 sun highlight pass; 0 = neither): the PC car look of the host drawer's PC vehicle
    // parts, per vertex. nat[26].xyz the eye in the mesh's space, nat[25].yz the env weight's base and its Fresnel part (on
    // nat[19], the env strength), nat[27].rgb the highlight colour, nat[28].xyz the direction to the sun, nat[25].w its power.
    // The added light fades with the fog (FGE is off on these additive passes)
    [branch] if (nat[25].x > 0.5)
    {
        const float3 n = normalize(i.nrm);
        const float3 v = normalize(nat[26].xyz - i.pos);
        const float ndv = saturate(dot(n, v));
        float3 rgb;
        if (nat[25].x < 1.5)
        {
            const float f = 1.0 - ndv;
            rgb = nat[19].rgb * (nat[25].y + nat[25].z * (f * f * f * f * f));
        }
        else
        {
            const float3 l = nat[28].xyz;
            const float nh = saturate(dot(n, normalize(l + v)));
            rgb = dot(n, l) > 0.0 ? nat[27].rgb * pow(nh, nat[25].w) : float3(0.0, 0.0, 0.0);
        }
        const float fade = nat[7].x > 0.5 ? o.fog : 1.0;
        o.col = float4(min(rgb * fade, 255.0), nat[21].x) / 255.0;
    }
    o.colFlat = o.col;
    return o;
}
VSOut vs_lit(LitIn i) { return nativeLit(i); } // [sa] the body is shared with the motion variant below (an entry point cannot be called)

// [sa] Motion vectors for a temporal upscaler / frame generator (docs/UPSCALING.md "Motion vectors"). After the frame's 3D
// (gs_hw.cpp flushMotion) each native draw that wrote the depth is drawn again into the motion target, depth-tested
// GreaterEqual against the frame's depth with a small offset towards the camera (motionParams.z), so only its visible
// pixels take it. The position is the colour draw's (the same vs_world / vs_world_mesh / vs_lit code, constants and
// jitter); the value is where the pixel's point was in the previous frame minus where it is now, in target pixels (MetalFX's
// convention: current -> previous, y down). The alpha test of the draw is repeated (ps_motion), so a tree's cut-out leaves
// keep the motion of what is behind them.
cbuffer Motion : register(b2)
{
    float4 motionPrev[4]; // the previous window matrix, columns like nat[0..3]: the paired draw's (interp_pair.h) or the
                          // camera's motion applied to this one (prevByCamera)
    float4 motionParams;  // xy: target pixels per PS2 pixel; z: depth offset towards the camera (0..1 units); w: 1 = no history
                          // (zero motion)
};

struct MotionOut
{
    float4 pos : SV_Position;
    float3 cur : TEXCOORD0;  // the window position S.xyw now (perspective-correct: divided per pixel)
    float3 prev : TEXCOORD1; // ... in the previous frame
    noperspective float3 stq : TEXCOORD2;
    noperspective float alpha : TEXCOORD3; // the vertex colour's alpha (0..1), for the alpha test
#if SA_SPIRV
    float2 clipv : TEXCOORD4; // [sa] as VSOut's
#endif
#if !(SA_SPIRV && NO_CLIP_DISTANCE)
    float2 clip : SV_ClipDistance0;
#endif
};

#if SA_SPIRV
struct PSMotionIn // [sa] as PSIn: no clip distances in a fragment shader
{
    float4 pos : SV_Position;
    float3 cur : TEXCOORD0;
    float3 prev : TEXCOORD1;
    noperspective float3 stq : TEXCOORD2;
    noperspective float alpha : TEXCOORD3;
    float2 clipv : TEXCOORD4;
};
#else
#define PSMotionIn MotionOut
#endif

MotionOut motionOut(VSOut o, float3 p)
{
    MotionOut m;
    m.pos = o.pos;
    m.pos.z = min(m.pos.z + motionParams.z * m.pos.w, m.pos.w); // reversed depth: larger = nearer
#if SA_SPIRV
    m.clipv = o.clipv;
#endif
#if !(SA_SPIRV && NO_CLIP_DISTANCE)
    m.clip = o.clip;
#endif
    m.stq = o.stq;
    m.alpha = o.col.a;
    const float4 S = nat[0] * p.x + nat[1] * p.y + nat[2] * p.z + nat[3];
    const float4 P = motionPrev[0] * p.x + motionPrev[1] * p.y + motionPrev[2] * p.z + motionPrev[3];
    m.cur = S.xyw;
    m.prev = P.xyw;
    return m;
}

MotionOut vs_world_motion(WorldIn i) { return motionOut(nativeWorld(i), i.pos); }
MotionOut vs_world_mesh_motion(WorldMeshIn i) { return motionOut(nativeWorldMesh(i), i.pos); }
MotionOut vs_lit_motion(LitIn i) { return motionOut(nativeLit(i), i.pos); }

Texture2D<float4> tex : register(t0);
SamplerState hwSampler : register(s0); // anisotropic filtering (linearIipFgeAte.x == 2); the gather path's wrapping (3)

int wrapc(int c, int size, int mode, int mn, int mx)
{
    int r = (c & mn) | mx;                       // REGION_REPEAT
    // REPEAT. GS sizes are powers of two: a mask, the same result as the modulo for every c; native effect buffers need
    // not be. The modulo is two integer divisions per coordinate and tap (~2 ms of the helicopter's dust at 3x,
    // upstream performance notes)
    [branch] if (mode == 0)
    {
        [branch] if ((size & (size - 1)) == 0) r = c & (size - 1);
        else r = ((c % size) + size) % size;
    }
    else if (mode == 1) r = clamp(c, 0, size - 1); // CLAMP
    else if (mode == 2) r = clamp(c, mn, mx);    // REGION_CLAMP
    return r;
}

// the render target read: its pixels per PS2 pixel (x, y)
float2 rtScale2()
{
    return float2(targetRtFix.z, rtOrigin.w);
}

float4 fetchTexel(int2 t)
{
    t.x = wrapc(t.x, texSizeWrap.x, texSizeWrap.z, region.x, region.y);
    t.y = wrapc(t.y, texSizeWrap.y, texSizeWrap.w, region.z, region.w);
    int2 at = t;
    if (atstArefAfailRt.w == 1)
        at = int2((float2(t) + rtOrigin.xy + 0.5) * rtScale2());
    return tex.Load(int3(at, 0)) * 255.0;
}

// A render target read 1:1 (a copy of the picture, texture texel = target pixel; atstArefAfailRt.w == 2): sampled at the
// target's own resolution instead of once per PS2 texel, so a copy keeps the internal resolution. The wrap / clamp
// still works on PS2 texels (a clamped coordinate takes the nearest sample inside the allowed texel). At scale 1 this
// fetches the same texels as fetchTexel.
float4 fetchRtFull(int2 c)
{
    const float2 s = rtScale2();
    const int2 t = int2(floor((float2(c) + 0.5) / s - rtOrigin.xy));
    int2 w;
    w.x = wrapc(t.x, texSizeWrap.x, texSizeWrap.z, region.x, region.y);
    w.y = wrapc(t.y, texSizeWrap.y, texSizeWrap.w, region.z, region.w);
    // the target pixels of texel w (non-integer scales: the native frame)
    const int2 lo = int2(ceil((float2(w) + rtOrigin.xy) * s - 0.5));
    const int2 hi = int2(ceil((float2(w) + rtOrigin.xy + 1.0) * s - 0.5)) - 1;
    const int2 at = clamp(c, lo, max(lo, hi));
    return tex.Load(int3(at, 0)) * 255.0;
}

float4 sampleRtFull(float2 uv)
{
    const float2 h = (uv + rtOrigin.xy) * rtScale2(); // target texels
    [branch] if (linearIipFgeAte.x == 0)
        return fetchRtFull(int2(floor(h)));
    const float2 p = h - 0.5;
    const int2 i = int2(floor(p));
    const float2 f = p - float2(i);
    const float4 c00 = fetchRtFull(i), c10 = fetchRtFull(i + int2(1, 0));
    const float4 c01 = fetchRtFull(i + int2(0, 1)), c11 = fetchRtFull(i + int2(1, 1));
    return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
}

static bool g_gatherMismatch = false; // PS2X_HW_GATHER=verify (sampleTex mode 4)

// The GS's bilinear (its texels, its weights) with the 2x2 texels fetched by Gather (linearIipFgeAte.x 3 / 4): a
// power-of-two texture with plain REPEAT / CLAMP wrapping, bound with a nearest sampler of the same wrapping (gs_hw.cpp
// m_gatherSampler). The top-left texel is wrapped / clamped here, so the gather point is a texel corner inside the
// texture, where the hardware's footprint is exact; the right / bottom neighbour wraps or clamps in the sampler. The
// same values as fetchTexel's four loads, without their per-tap wrap arithmetic (the helicopter's dust: ~60 screens of
// textured overdraw a frame, (upstream notes, not kept).
float4 sampleGather(float2 uv)
{
    const float2 p = uv - 0.5;
    const int2 i = int2(floor(p));
    const float2 f = p - floor(p);
    const int2 size = texSizeWrap.xy;
    int2 w;
    w.x = texSizeWrap.z == 0 ? (i.x & (size.x - 1)) : clamp(i.x, -1, size.x - 1);
    w.y = texSizeWrap.w == 0 ? (i.y & (size.y - 1)) : clamp(i.y, -1, size.y - 1);
    const float2 at = (float2(w) + 1.0) / float2(size);
    // Gather order: x (u0, v1), y (u1, v1), z (u1, v0), w (u0, v0)
    const float4 gr = tex.GatherRed(hwSampler, at), gg = tex.GatherGreen(hwSampler, at);
    const float4 gb = tex.GatherBlue(hwSampler, at), ga = tex.GatherAlpha(hwSampler, at);
    const float4 c00 = float4(gr.w, gg.w, gb.w, ga.w) * 255.0, c10 = float4(gr.z, gg.z, gb.z, ga.z) * 255.0;
    const float4 c01 = float4(gr.x, gg.x, gb.x, ga.x) * 255.0, c11 = float4(gr.y, gg.y, gb.y, ga.y) * 255.0;
#if SAMPLE_MODE == 0
    // mode 4 (PS2X_HW_GATHER=verify, the full shader): the four loads as well; a texel that differs paints the pixel magenta
    [branch] if (linearIipFgeAte.x == 4)
        g_gatherMismatch = any(c00 != fetchTexel(i)) || any(c10 != fetchTexel(i + int2(1, 0))) ||
                           any(c01 != fetchTexel(i + int2(0, 1))) || any(c11 != fetchTexel(i + int2(1, 1)));
#endif
    return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
}

// the GS's bilinear by four loads (the wrap worked out per tap: region modes, render targets read per PS2 texel)
float4 sampleBilinear(float2 uv)
{
    const float2 p = uv - 0.5;
    const int2 i = int2(floor(p));
    const float2 f = p - float2(i);
    const float4 c00 = fetchTexel(i), c10 = fetchTexel(i + int2(1, 0));
    const float4 c01 = fetchTexel(i + int2(0, 1)), c11 = fetchTexel(i + int2(1, 1));
    return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
}

// A filtered read of a render target (atstArefAfailRt.w == 3): the reflection map's copy of the frame with "Car
// reflections: Smooth" (gs_hw.cpp gsHwSetTargetFilter). Instead of the GS's four taps out of the ~5 x 3.5 frame pixels
// a map texel stands for, a tent filter over the texel's footprint and its neighbours' (half-width filterSize.xy,
// source texels) at the source's own resolution: a car panel's reflection, one map texel, follows the picture smoothly
// as the camera moves instead of jumping with whatever single pixel lands on the tap (upstream notes, not kept). At
// most 16 taps per axis (every pixel up to ~1440p, a stride above).
// Only the target pixels that are ever read get the filter: the paint reads the map one target pixel per PS2 texel
// (fetchTexel: the pixel at the texel's centre), so a map drawn above 1x has ~16k such pixels of its 100k+; the others
// take the GS's four taps (filterDest.xy: the target's own scale). Filtering all of them cost ~1.1 ms per copy at 4x3
// (GTX 1080 Ti), this ~0.2 ms (the GS's own read: 0.04).
static float2 g_pixel; // SV_Position of the pixel being shaded (ps_main)

// [sa] DIMX entry k = row * 4 + column: a signed 3-bit value at bit 4k
int ditherAt(int k)
{
    const uint bits = (k < 8) ? uint(dstFormat.y) : uint(dstFormat.z);
    const int v = int((bits >> uint((k & 7) * 4)) & 7u);
    return v >= 4 ? v - 8 : v;
}

// [sa] what a PSMCT16 / PSMCT16S frame keeps of a colour (0..255): the GS adds the dither, clamps, drops the low 3 bits
float3 to16Bit(float3 rgb)
{
    const float3 c = floor(rgb);
    if (dstFormat.x == 3)
        return floor(c / 8.0) * 8.0;
    if (dstFormat.x == 1)
    {
        const int2 p = int2(floor(g_pixel / max(dstScale.xy, 0.001)));
        return floor(clamp(c + float(ditherAt((p.y & 3) * 4 + (p.x & 3))), 0.0, 255.0) / 8.0) * 8.0;
    }
    float3 sum = 0.0;
    [unroll] for (int k = 0; k < 16; ++k)
        sum += floor(clamp(c + float(ditherAt(k)), 0.0, 255.0) / 8.0) * 8.0;
    return sum / 16.0;
}

float4 sampleRtFiltered(float2 uv)
{
    const float2 ds = max(filterDest.xy, 1.0);
    const float2 P = floor(g_pixel);
    const float2 t = floor((P + 0.5) / ds); // the PS2 texel this target pixel is in
    [branch] if (any(floor((t + 0.5) * ds) != P))
        return sampleBilinear(uv); // not the pixel a texel read takes
    const float2 s = rtScale2();
    const float2 halfSize = max(filterSize.xy, 0.5);
    uint tw, th;
    tex.GetDimensions(tw, th);
    const int2 maxPx = min(int2(tw, th), int2(ceil(filterSize.zw * s))) - 1;
    const int2 p0 = clamp(int2(ceil((uv - halfSize + rtOrigin.xy) * s - 0.5)), int2(0, 0), maxPx);
    const int2 p1 = clamp(int2(floor((uv + halfSize + rtOrigin.xy) * s - 0.5)), p0, maxPx);
    const int2 step = max(int2(1, 1), (p1 - p0 + 16) / 16);
    float4 sum = 0.0;
    float weights = 0.0;
    [loop] for (int y = p0.y; y <= p1.y; y += step.y)
    {
        const float wy = max(0.0, 1.0 - abs((float(y) + 0.5) / s.y - rtOrigin.y - uv.y) / halfSize.y);
        [loop] for (int x = p0.x; x <= p1.x; x += step.x)
        {
            const float w = wy * max(0.0, 1.0 - abs((float(x) + 0.5) / s.x - rtOrigin.x - uv.x) / halfSize.x);
            sum += tex.Load(int3(x, y, 0)) * w;
            weights += w;
        }
    }
    return weights > 0.0 ? sum * (255.0 / weights) : fetchTexel(int2(floor(uv)));
}

#if SAMPLE_MODE < 2
// [sa] A small HUD picture drawn several times larger (the second screen, linearIipFgeAte.x == 5): the GS's bilinear shows its texels as
// steps. Here the 4 x 4 texels round the point vote: each of the four nearest colours counts the texels like it, near ones more, and the
// colour with the most wins, so an edge runs along the smooth line between them, one target pixel wide. A soft shade stays soft (its
// neighbours are like it). Up to 1.5 times the size it is the plain bilinear.
float4 sampleSmooth(float2 uv)
{
    const float2 size = max(abs(ddx(uv)) + abs(ddy(uv)), 1e-4);
    const float grow = 1.0 / max(size.x, size.y); // target pixels per texel
    [branch] if (grow < 1.5)
        return sampleBilinear(uv);
    const float2 p = uv - 0.5;
    const int2 i = int2(floor(p));
    const float2 f = p - float2(i);
    // Four texels round the pixel that are nearly the same: no edge here (most of a HUD picture), and no more texels are read.
    const float4 n00 = fetchTexel(i), n10 = fetchTexel(i + int2(1, 0)), n01 = fetchTexel(i + int2(0, 1)), n11 = fetchTexel(i + int2(1, 1));
    const float4 apart = max(max(n00, n10), max(n01, n11)) - min(min(n00, n10), min(n01, n11));
    [branch] if (apart.a < 3.0 && (max(apart.r, max(apart.g, apart.b)) < 28.0 || max(n00.a, n11.a) < 1.0))
        return lerp(lerp(n00, n10, f.x), lerp(n01, n11, f.x), f.y);
    // The 4 x 4 without its corners
    const int2 at12[12] = {int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1), int2(0, -1), int2(1, -1), int2(-1, 0), int2(2, 0), int2(-1, 1), int2(2, 1), int2(0, 2), int2(1, 2)};
    float4 c[12], q[12]; // the texels, and as they show (colour as far as it covers)
    float w[12];
    [unroll] for (int k = 0; k < 12; ++k)
    {
        const int2 o = at12[k];
        const float2 d = float2(o) - f;
        if (k < 4)
            c[k] = k == 0 ? n00 : k == 1 ? n10 : k == 2 ? n01 : n11;
        else
            c[k] = fetchTexel(i + o);
        q[k] = float4(c[k].rgb * (min(c[k].a, 128.0) / 128.0), min(c[k].a, 128.0) * 2.0);
        w[k] = exp(-dot(d, d) * 1.6);
    }
    const float sharp = clamp(grow * 2.0, 3.0, 14.0);
    float4 sum = 0.0;
    float cover = 0.0, weights = 0.0;
    [unroll] for (int at = 0; at < 4; ++at)
    {
        float votes = 0.0;
        [unroll] for (int m = 0; m < 12; ++m)
        {
            const float4 e = (q[m] - q[at]) / 40.0;
            votes += w[m] * exp(-dot(e, e));
        }
        const float share = pow(votes, sharp) * w[at];
        sum += float4(c[at].rgb * c[at].a, c[at].a) * share;
        cover += c[at].a * share;
        weights += share;
    }
    // a clear texel's colour does not show: the mean of the colours as far as they cover (all clear: the nearest one's)
    return cover > 0.001 * weights ? float4(sum.rgb / cover, sum.a / weights) : c[(f.y < 0.5 ? 0 : 2) + (f.x < 0.5 ? 0 : 1)];
}
#endif

float4 sampleTex(float2 uv)
{
#if SAMPLE_MODE == 2
    return fetchTexel(int2(floor(uv)));
#elif SAMPLE_MODE == 3
    return sampleBilinear(uv);
#elif SAMPLE_MODE == 4
    return tex.SampleBias(hwSampler, uv / float2(texSizeWrap.xy), dstScale.z) * 255.0;
#elif SAMPLE_MODE == 5
    return sampleGather(uv);
#elif SAMPLE_MODE == 6
    return sampleRtFull(uv);
#else
    float4 r;
    [branch] if (atstArefAfailRt.w == 2)
    {
        r = sampleRtFull(uv);
    }
    else if (atstArefAfailRt.w == 3)
    {
        r = sampleRtFiltered(uv); // only the full shader (SAMPLE_MODE 0) has it: drawSampleMode picks that one
    }
    else if (linearIipFgeAte.x == 2)
    {
        // a game texture with plain wrapping, sampled by the hardware (trilinear, anisotropic); the option
        r = tex.SampleBias(hwSampler, uv / float2(texSizeWrap.xy), dstScale.z) * 255.0;
    }
    else if (linearIipFgeAte.x == 5)
    {
        r = sampleSmooth(uv);
    }
    else if (linearIipFgeAte.x >= 3)
    {
        r = sampleGather(uv);
    }
    else if (linearIipFgeAte.x == 0)
    {
        r = fetchTexel(int2(floor(uv)));
    }
    else
    {
        r = sampleBilinear(uv);
    }
    return r;
#endif
}

struct PSOut
{
    float4 color : SV_Target0;
#if DUAL_SOURCE == 1
    float4 blend : SV_Target1;
#endif
#if SHADER_DEPTH
    float depth : SV_Depth;
#endif
};

PSOut ps_main(PSIn i)
{
    PSOut o;
#if SA_SPIRV && !SOLID
    if (any(i.clipv < 0.0)) // [sa] behind a clip plane (NO_CLIP_DISTANCE vertex shaders; never otherwise)
        discard;
#endif
    g_pixel = i.pos.xy;
    // GS Z is Z24/Z32 / 2^n: written directly (going through GL's NDC rounded near values and collapsed far ones; with
    // D3D / Vulkan's 0..1 depth the rasterised value is the same: SHADER_DEPTH 0)
#if SHADER_DEPTH
    o.depth = i.depth;
#endif
    float4 shaded = i.col, flatCol = i.colFlat;
    float fog = i.fog;
    if (flatCol.x < -0.5) // [sa] clippedColour
    {
        shaded = saturate(shaded / i.stq.z);
        fog = saturate(fog / i.stq.z);
        flatCol.x += 2.0;
    }
    const float4 vc = floor((linearIipFgeAte.y == 1 ? shaded : flatCol) * 255.0 + 0.5);
    float4 c = vc;
#if SAMPLE_MODE != 1
    if (tmeTfxTccFst.x == 1)
    {
        const float2 uv = (tmeTfxTccFst.w == 1) ? i.stq.xy : (i.stq.xy / i.stq.z) * float2(texSizeWrap.xy);
        const float4 t = sampleTex(uv);
        const int tfx = tmeTfxTccFst.y;
        const bool tcc = tmeTfxTccFst.z == 1;
        if (tfx == 0) { c.rgb = t.rgb * vc.rgb / 128.0; c.a = tcc ? t.a * vc.a / 128.0 : vc.a; }
        else if (tfx == 1) { c.rgb = t.rgb; c.a = tcc ? t.a : vc.a; }
        else if (tfx == 2) { c.rgb = t.rgb * vc.rgb / 128.0 + vc.a; c.a = tcc ? t.a + vc.a : vc.a; }
        else { c.rgb = t.rgb * vc.rgb / 128.0 + vc.a; c.a = tcc ? t.a : vc.a; }
    }
#endif
    c = clamp(floor(c), 0.0, 255.0);
    if (linearIipFgeAte.z == 1)
    {
        const float f = floor(fog * 255.0 + 0.5);
        c.rgb = floor((c.rgb * f + fogColor.rgb * (255.0 - f)) / 255.0);
    }
#if !SOLID
    bool passed = true;
    if (linearIipFgeAte.w == 1)
    {
        const float a = c.a, r = float(atstArefAfailRt.y);
        const int atst = atstArefAfailRt.x;
        if (atst == 0) passed = false;
        else if (atst == 2) passed = a < r;
        else if (atst == 3) passed = a <= r;
        else if (atst == 4) passed = a == r;
        else if (atst == 5) passed = a >= r;
        else if (atst == 6) passed = a > r;
        else if (atst == 7) passed = a != r;
    }
    if (atstArefAfailRt.z == 0 && !passed) discard;
    if (atstArefAfailRt.z == 1 && passed) discard;
#endif
    const int bc = blendCPremul.x;
    const float cf = (bc == 0) ? c.a / 128.0 : ((bc == 2) ? targetRtFix.w / 128.0 : 1.0);
    float3 rgb = c.rgb;
    if (blendCPremul.y == 1) rgb *= cf;
    else if (blendCPremul.y == 2) rgb *= (1.0 + cf);
    else if (blendCPremul.y == 3) rgb = cf * 255.0; // [sa] the colour becomes C (source factor DstColor: Cd*(1+C))
    else if (blendCPremul.y == 4) rgb *= cf / (1.0 + cf); // [sa] (Cd-Cs)*C + Cd's first pass: Cd - Cs*C/(1+C), then times (1+C)
    else if (blendCPremul.y == 5) rgb = cf * 2.0 * rgb; // [sa] SA_GRAIN_BLEND=4: C modulated by the noise texture's grey
    if (dstFormat.x != 0)
        rgb = to16Bit(rgb);
    o.color = float4(rgb / 255.0, c.a / 255.0);
    if (g_gatherMismatch)
        o.color = float4(1.0, 0.0, 1.0, 1.0);
#if DUAL_SOURCE == 1
    o.blend = min(cf, 1.0).xxxx;
#elif DUAL_SOURCE == 2
    o.color.a = min(cf, 1.0); // [android] C (ALPHA.C = As here): the single-source blend factor
#endif
    return o;
}

// [sa] ps_main for the ground grass (gs_hw.cpp grassDraw), which lies 10 to 30 times over every pixel of a field: a recorded draw with
// STQ, MODULATE with the texture's alpha, A >= AREF, (Cs - Cd) * As + Cd, a 32-bit frame. The same arithmetic without the choices.
PSOut ps_grass(PSIn i)
{
    PSOut o;
    const float4 t = sampleTex((i.stq.xy / i.stq.z) * float2(texSizeWrap.xy));
    float4 c = clamp(floor(t * floor(i.col * 255.0 + 0.5) / 128.0), 0.0, 255.0);
    if (linearIipFgeAte.w == 1 && (c.a >= float(atstArefAfailRt.y)) == (atstArefAfailRt.z == 1))
        discard;
    if (linearIipFgeAte.z == 1)
    {
        const float f = floor(i.fog * 255.0 + 0.5);
        c.rgb = floor((c.rgb * f + fogColor.rgb * (255.0 - f)) / 255.0);
    }
    o.color = c / 255.0;
#if DUAL_SOURCE == 1
    o.blend = min(c.a / 128.0, 1.0).xxxx;
#elif DUAL_SOURCE == 2
    o.color.a = min(c.a / 128.0, 1.0);
#endif
#if SHADER_DEPTH
    o.depth = i.depth;
#endif
    return o;
}

// [sa] The motion target's pixel (see MotionOut above): the draw's alpha test as ps_main does it (texture function, TCC), then
// previous minus current position in target pixels. A pixel whose point was behind the camera, or a draw without history,
// takes zero.
float4 ps_motion(PSMotionIn i) : SV_Target0
{
#if SA_SPIRV
    if (any(i.clipv < 0.0)) // [sa] as ps_main
        discard;
#endif
    g_pixel = i.pos.xy;
    if (linearIipFgeAte.w == 1 && tmeTfxTccFst.x == 1)
    {
        const float va = floor(i.alpha * 255.0 + 0.5);
        const float2 uv = (tmeTfxTccFst.w == 1) ? i.stq.xy : (i.stq.xy / i.stq.z) * float2(texSizeWrap.xy);
        const float ta = sampleTex(uv).a;
        const int tfx = tmeTfxTccFst.y;
        const bool tcc = tmeTfxTccFst.z == 1;
        float a = va;
        if (tcc)
            a = tfx == 0 ? ta * va / 128.0 : tfx == 2 ? ta + va : ta;
        a = clamp(floor(a), 0.0, 255.0);
        const float r = float(atstArefAfailRt.y);
        const int atst = atstArefAfailRt.x;
        bool passed = true;
        if (atst == 0) passed = false;
        else if (atst == 2) passed = a < r;
        else if (atst == 3) passed = a <= r;
        else if (atst == 4) passed = a == r;
        else if (atst == 5) passed = a >= r;
        else if (atst == 6) passed = a > r;
        else if (atst == 7) passed = a != r;
        if (!passed)
            discard;
    }
    if (motionParams.w > 0.5 || i.prev.z <= 1e-4 || i.cur.z <= 1e-4)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 now = i.cur.xy / i.cur.z, before = i.prev.xy / i.prev.z;
    return float4((before - now) * motionParams.xy, 0.0, 0.0);
}
