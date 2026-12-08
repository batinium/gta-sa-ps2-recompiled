// [sa] Spatial upscaling of the game's picture (docs/UPSCALING.md, render/upscaler.cpp): an edge-adaptive upsampling pass
// (ps_easu) into a texture at the output size, then a contrast-adaptive sharpening pass (ps_rcas) drawn where the picture
// goes. The method is AMD FidelityFX Super Resolution 1's (EASU + RCAS, published under the MIT licence): written here from
// its description - a 12-tap neighbourhood, a local edge direction and strength from luma, a Lanczos-2-like kernel
// stretched along the edge, clamped to the 2x2 inputs around the sample; then a 5-tap sharpening whose strength is limited
// so it never pushes a pixel past its neighbours' range. Plain pixel shaders (no compute), so every RHI backend runs them.

cbuffer Params : register(b0)
{
    float4 rect;   // the quad: NDC left, top, right, bottom
    float4 scale;  // xy: input pixels per output pixel; zw: the output pixel (0, 0)'s place in the input (0.5 * scale - 0.5)
    int4 srcMax;   // xy: the last input pixel (used width - 1, height - 1); zw: the output region's top-left in the target
    float4 sharp;  // x: RCAS sharpness (1 = most, 0 = off: a plain copy); y: 1 = luma noise damping
};

struct VSOut
{
    float4 pos : SV_Position;
};

VSOut vs_main(uint id : SV_VertexID)
{
    const float2 c = float2(id & 1, id >> 1);
    VSOut o;
    o.pos = float4(lerp(rect.x, rect.z, c.x), lerp(rect.y, rect.w, c.y), 0.0, 1.0);
    return o;
}

Texture2D<float4> source : register(t0);
SamplerState sourceSampler : register(s0); // bound by the RHI's slot convention, unused (every read is a Load)

float3 tap(int2 p)
{
    return source.Load(int3(clamp(p, int2(0, 0), srcMax.xy), 0)).rgb;
}

// the luma both passes analyse: green weighted most (cheap, as the edge test needs only an ordering)
float luma(float3 c)
{
    return c.g + 0.5 * (c.r + c.b);
}

// one of the four inner taps' share of the edge direction and strength: its four neighbours l, r (across), u, d (down)
void edgeOf(float l, float r, float u, float d, float c, float w, inout float2 dir, inout float len)
{
    const float dx = r - l, dy = d - u;
    // how much of the step across is one-sided: 1 = an edge, 0 = a ramp or flat
    const float ex = saturate(abs(dx) / max(max(abs(r - c), abs(c - l)), 1.0 / 4096.0));
    const float ey = saturate(abs(dy) / max(max(abs(d - c), abs(c - u)), 1.0 / 4096.0));
    dir += float2(dx, dy) * w;
    len += (ex * ex + ey * ey) * w;
}

// a kernel tap: offset `v` from the sample point (input pixels), rotated into the edge's frame and stretched
void kernelTap(float2 v, float2 dir, float2 len2, float lobe, float clipD2, float3 c, inout float3 acc, inout float wsum)
{
    float2 r = float2(v.x * dir.x + v.y * dir.y, -v.x * dir.y + v.y * dir.x) * len2;
    const float d2 = min(dot(r, r), clipD2);
    // Lanczos-2 approximated by polynomials: (25/16 (2/5 d2 - 1)^2 - 9/16) * (lobe d2 - 1)^2
    float base = 0.4 * d2 - 1.0;
    float win = lobe * d2 - 1.0;
    base = 1.5625 * base * base - 0.5625;
    const float w = base * win * win;
    acc += c * w;
    wsum += w;
}

float4 ps_easu(VSOut i) : SV_Target
{
    const float2 out_px = floor(i.pos.xy) - float2(srcMax.zw);
    const float2 pp = out_px * scale.xy + scale.zw; // the sample point, input pixel centres at integers
    const float2 fp = floor(pp);
    const float2 f = pp - fp;
    const int2 o = int2(fp);
    //      b c
    //    e f g h
    //    i j k l
    //      n o
    const float3 cb = tap(o + int2(0, -1)), cc = tap(o + int2(1, -1));
    const float3 ce = tap(o + int2(-1, 0)), cf = tap(o), cg = tap(o + int2(1, 0)), ch = tap(o + int2(2, 0));
    const float3 ci = tap(o + int2(-1, 1)), cj = tap(o + int2(0, 1)), ck = tap(o + int2(1, 1)), cl = tap(o + int2(2, 1));
    const float3 cn = tap(o + int2(0, 2)), co = tap(o + int2(1, 2));
    const float lb = luma(cb), lc = luma(cc), le = luma(ce), lf = luma(cf), lg = luma(cg), lh = luma(ch);
    const float li = luma(ci), lj = luma(cj), lk = luma(ck), ll = luma(cl), ln = luma(cn), lo = luma(co);

    // the edge: each inner tap's gradient and one-sidedness, weighted by its bilinear share of the sample point
    float2 dir = float2(0.0, 0.0);
    float len = 0.0;
    edgeOf(le, lg, lb, lj, lf, (1.0 - f.x) * (1.0 - f.y), dir, len);
    edgeOf(lf, lh, lc, lk, lg, f.x * (1.0 - f.y), dir, len);
    edgeOf(li, lk, lf, ln, lj, (1.0 - f.x) * f.y, dir, len);
    edgeOf(lj, ll, lg, lo, lk, f.x * f.y, dir, len);
    const float dd = dot(dir, dir);
    if (dd < 1.0 / 32768.0)
        dir = float2(1.0, 0.0);
    else
        dir *= rsqrt(dd);
    len = saturate(len * 0.5);
    len *= len;
    // along an edge (strong len) the kernel stretches along it (up to sqrt 2 on a diagonal) and narrows across
    const float stretch = dot(dir, dir) / max(max(abs(dir.x), abs(dir.y)), 1.0 / 32768.0);
    const float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    // the window: wide (soft) on flat areas, narrow (sharp, a negative lobe) on edges
    const float lobe = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    const float clipD2 = 1.0 / lobe;

    float3 acc = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    kernelTap(float2(0.0, -1.0) - f, dir, len2, lobe, clipD2, cb, acc, wsum);
    kernelTap(float2(1.0, -1.0) - f, dir, len2, lobe, clipD2, cc, acc, wsum);
    kernelTap(float2(-1.0, 1.0) - f, dir, len2, lobe, clipD2, ci, acc, wsum);
    kernelTap(float2(0.0, 1.0) - f, dir, len2, lobe, clipD2, cj, acc, wsum);
    kernelTap(float2(0.0, 0.0) - f, dir, len2, lobe, clipD2, cf, acc, wsum);
    kernelTap(float2(-1.0, 0.0) - f, dir, len2, lobe, clipD2, ce, acc, wsum);
    kernelTap(float2(1.0, 1.0) - f, dir, len2, lobe, clipD2, ck, acc, wsum);
    kernelTap(float2(2.0, 1.0) - f, dir, len2, lobe, clipD2, cl, acc, wsum);
    kernelTap(float2(2.0, 0.0) - f, dir, len2, lobe, clipD2, ch, acc, wsum);
    kernelTap(float2(1.0, 0.0) - f, dir, len2, lobe, clipD2, cg, acc, wsum);
    kernelTap(float2(1.0, 2.0) - f, dir, len2, lobe, clipD2, co, acc, wsum);
    kernelTap(float2(0.0, 2.0) - f, dir, len2, lobe, clipD2, cn, acc, wsum);
    // no ringing: within the range of the 2x2 inputs around the sample
    const float3 mn = min(min(cf, cg), min(cj, ck));
    const float3 mx = max(max(cf, cg), max(cj, ck));
    const float3 c = clamp(acc / max(wsum, 1.0 / 32768.0), mn, mx);
    return float4(c, 1.0);
}

float4 ps_rcas(VSOut i) : SV_Target
{
    const int2 p = int2(floor(i.pos.xy)) - srcMax.zw;
    //    b
    //  d e f
    //    h
    const float3 b = tap(p + int2(0, -1)), d = tap(p + int2(-1, 0)), e = tap(p), f = tap(p + int2(1, 0)), h = tap(p + int2(0, 1));
    if (sharp.x <= 0.0)
        return float4(e, 1.0);
    const float3 mn4 = min(min(b, d), min(f, h));
    const float3 mx4 = max(max(b, d), max(f, h));
    // the largest negative lobe that keeps the result inside [0, 1] for each channel: limited by how close the
    // neighbourhood already is to black (hitMin) or white (hitMax)
    const float3 hitMin = mn4 / max(4.0 * mx4, 1.0 / 1024.0);
    const float3 hitMax = (1.0 - mx4) / min(4.0 * mn4 - 4.0, -1.0 / 1024.0);
    const float3 lobeRgb = max(-hitMin, hitMax);
    const float limit = 0.25 - 1.0 / 16.0;
    float lobe = max(-limit, min(max(lobeRgb.r, max(lobeRgb.g, lobeRgb.b)), 0.0)) * sharp.x;
    if (sharp.y > 0.5) // less on noise: where the centre's luma stands out from a flat neighbourhood
    {
        const float lb = luma(b), ld = luma(d), le = luma(e), lf = luma(f), lh = luma(h);
        float nz = 0.25 * (lb + ld + lf + lh) - le;
        const float range = max(max(max(lb, ld), max(lf, lh)), le) - min(min(min(lb, ld), min(lf, lh)), le);
        nz = saturate(abs(nz) / max(range, 1.0 / 1024.0));
        lobe *= 1.0 - 0.5 * nz;
    }
    const float3 c = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    return float4(saturate(c), 1.0);
}

// [sa] P3 (docs/UPSCALING.md "The HUD after the upscaler"): the game's HUD over the upscaled HUD-less picture. Drawn over the
// upscaler's result (the same quad), alpha-blended: where the picture with its HUD (t0) differs from the same picture before
// the HUD (t1), the picture with the HUD (bilinear from the render size), elsewhere nothing (the upscaled world shows).
// scale.xy and srcMax.zw as for ps_rcas: input pixels per output pixel, the region's top-left in the target.
Texture2D<float4> hudlessPicture : register(t1);
SamplerState hudlessSampler : register(s1);

float4 ps_hud(VSOut i) : SV_Target
{
    float w, h;
    source.GetDimensions(w, h);
    const float2 inPix = (i.pos.xy - float2(srcMax.zw)) * scale.xy;
    const float2 uv = inPix / float2(w, h);
    const float4 full = source.Sample(sourceSampler, uv);
    const float4 less = hudlessPicture.Sample(hudlessSampler, uv);
    const float3 d = abs(full.rgb - less.rgb);
    return float4(full.rgb, saturate(max(d.r, max(d.g, d.b)) * 32.0));
}
