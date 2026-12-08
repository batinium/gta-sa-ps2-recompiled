#pragma once

#include "runtime/gs/gs_types.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// [gta-recomp] An image upload's pixels, interned by the VIF1 chain walker (ps2_memory.cpp ChainImageStore,
// PS2X_CHAIN_IMAGES): the same texture sent again is the same object, handed to the GS by reference instead of copied
// through the chain, the render worker and the GS stage's queue. The bytes never change after interning; `hash` is
// their content key (ps2_memory.cpp chainImageHash), the GS's texture key for them. Reference counted: the store holds one, each GSRasterBackend::UploadImageShared call is given
// one (and releases it or keeps it, e.g. in a queued upload).
struct GSImageBytes
{
    std::atomic<uint32_t> refs{1};
    uint64_t hash = 0;
    std::vector<uint8_t> bytes;
    void retain() { refs.fetch_add(1u, std::memory_order_relaxed); }
    void release()
    {
        if (refs.fetch_sub(1u, std::memory_order_acq_rel) == 1u)
            delete this;
    }
};

// [gta-recomp] A draw whose untransformed vertices a game's packet-level HLE handler supplies; the renderer runs
// the matching vertex program on the GPU (docs/NATIVE_RENDERER.md, stage 4+). The GS state is the frontend's current
// one, as for a primitive the VU would have kicked.
struct GSNativeDraw
{
    enum Kind : uint32_t
    {
        VcsWorld = 1, // render/shaders/gs_draw.hlsl vs_world: prelit world (float3 pos, float3 uv, uint rgba; 32 bytes)
        VcsLit = 2,   // vs_lit: skinned + lit models (float3 skinned pos, float3 uv, float3 normal, pad; 48 bytes)
    };
    uint32_t kind = 0;
    bool transient = false;         // vertices change from draw to draw: sent with the frame, not cached
    uint64_t meshKey = 0;           // content hash of the vertex data ([sa] transient: the batch's identity from frame to frame
                                    // for the frame interpolation, 0 = none)
    const void *vertices = nullptr; // vertexCount * vertexStride bytes (read only when the mesh is not cached)
    uint32_t vertexStride = 0;
    uint32_t vertexCount = 0;
    uint32_t drawCount = 0;         // vertices drawn (a strip)
    float constants[124] = {};      // the vertex program's parameters (layout per kind, gs_draw.hlsl cbuffer Native)
    uint32_t constantCount = 0;
    // [sa] a host texture (gsHwRegisterHostTexture) drawn instead of the GS texture state: 0 = none. Modulated, bilinear,
    // wrapped; its alpha in the PS2's 0..128 scale. Meshes keyed with the top byte 0xF3 are host models: never evicted.
    uint64_t hostTexture = 0;
    // [sa] SA_WORLD_GPU_MESH: `vertices` are the RAW VU1 input quadwords of a d806 batch (vertexCount x 48 bytes: position
    // int32 x3 + ADC, uv int32 x2, four colour words day << 8 | night), meshKey their content hash. The renderer builds the
    // GPU mesh (triangle list, static ADC applied, plane vectors for the back-face test) once per key and the vertex shader
    // does the rest (gs_draw.hlsl vs_world_mesh). drawCount = 3 * the triangles the mesh has. Kind VcsWorld, not transient.
    bool rawWorld = false;
    // [sa] SA_WORLD_MESH_HINT, for rawWorld draws. 0: the renderer owns the mesh's residency (evicts it by its LRU, needs the vertices
    // whenever it does not have the mesh). 1: the submitter owns it - `vertices` are sent, the mesh is created if missing and then kept
    // until the submitter releases it (GSRasterBackend::ReleaseWorldMeshes). 2: a hint - NO vertices, the submitter knows the mesh is
    // resident (it sent it with 1 earlier on the same ordered queue and has not released it); the draw is made from the resident mesh.
    uint8_t worldResidency = 0;
};

class GSRasterBackend
{
public:
    virtual ~GSRasterBackend() = default;

    // [gta-recomp] Whether SubmitNative would take the draw - all it decides it on (the GS stage answers for it ahead,
    // runtime/ps2_render_worker.h)
    virtual bool AcceptsNative(const GSNativeDraw &draw) const
    {
        (void)draw;
        return false;
    }

    // [sa] SA_WORLD_MESH_HINT: the submitter lets go of these world meshes (GSNativeDraw::worldResidency 1). Advisory: a mesh the
    // frame being recorded still draws may stay (then the renderer manages it again until it is sent with residency 1 again).
    virtual void ReleaseWorldMeshes(const uint64_t *keys, size_t count)
    {
        (void)keys;
        (void)count;
    }

    // [gta-recomp] false: not supported (the caller lets the VU run instead)
    virtual bool SubmitNative(const GSDrawState &state, const GSNativeDraw &draw)
    {
        (void)state;
        (void)draw;
        return false;
    }

    // [gta-recomp] count vertices of one triangle / strip / fan with the state they are drawn with (GS::submitPackedKick):
    // the primitives Submit would get one vertex kick at a time; kick[i] = 0 for a vertex with ADC (no primitive ends
    // there). false: not handled (the caller takes the per-vertex path).
    virtual bool SubmitPacked(const GSDrawState &state, const GSVertex *vertices, const uint8_t *kick, uint32_t count)
    {
        (void)state;
        (void)vertices;
        (void)kick;
        (void)count;
        return false;
    }

    virtual void Initialize(uint8_t *vram, uint32_t vramSize) = 0;
    virtual void Reset() = 0;

    virtual void Submit(const GSPrimitiveBatch &batch) = 0;
    virtual void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut) = 0;

    virtual void BeginTransfer(const GSTransferCommand &command) = 0;
    virtual void UploadImage(const uint8_t *data, uint32_t sizeBytes) = 0;
    // [gta-recomp] the same as UploadImage(image->bytes); takes the caller's reference to `image`
    virtual void UploadImageShared(GSImageBytes *image)
    {
        UploadImage(image->bytes.data(), static_cast<uint32_t>(image->bytes.size()));
        image->release();
    }

    virtual void Flush() = 0;
    virtual void TextureFlush() = 0;
    virtual void Sync(GSSyncReason reason) = 0;
    virtual PresentationFrame Present(const GSPresentationRequest &request) = 0;

    virtual bool ClearFramebuffer(const GSContext &context, uint32_t rgba) = 0;
    virtual uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes) = 0;

    virtual uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const = 0;
    virtual void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) = 0;
    virtual void SnapshotVram(std::vector<uint8_t> &out) const = 0;
    virtual GSTransferSnapshot GetTransferSnapshot() const = 0;
};
