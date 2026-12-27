// [core] Models of another version of a game (a host mesh with host textures) drawn in place of the console model, by the native
// world renderer: no game address, no entity list. The console model is recognised by its geometry, as the VU1 receives it.
//
// A RenderWare PS2 model file holds its meshes as ready-made DMA packets (the Native Data PLG). Each mesh starts with a VU1 batch
// (MSCAL) whose first UNPACK is the batch's positions. firstBatchKeys() makes the key of those positions as the VU1 holds them
// (FNV-1a over the x, y, z words of every vertex); a native renderer computes the same key of a batch it is about to draw, looks it up
// here, and draws the host model with the batch's window matrix instead of the batch and of the rest of the console model.
//
// A model is loaded the first time it is seen (on a thread of its own): until then the console model is drawn.
//
// The other version may have joined several console models into one (a building into the model of its block): the console models
// it has no model of its own for are left out while a host model that holds them is drawn (addCovered, HostModel::holds).
#pragma once

#include "core/models/nif.h"
#include "core/rw/teximage.h"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class GS;

namespace core::modelswap
{
    // FNV-1a of position words, one step: the key a native renderer computes of a batch's positions
    constexpr uint64_t kKeyStart = 0xcbf29ce484222325ull;
    inline uint64_t keyStep(uint64_t key, uint32_t word) { return (key ^ word) * 0x100000001b3ull; }

    // the key of each mesh's first batch, in the order of the file's meshes; empty when it is no PS2 native geometry
    std::vector<uint64_t> firstBatchKeys(const uint8_t *file, size_t size);

    struct Vertex // the world shader's 32-byte vertex (GSNativeDraw::VcsWorld)
    {
        float pos[3];
        float uv[3];
        uint8_t colour[4];
        uint32_t night; // R | G << 8 | B << 16 by night (HostModel::nights), else 0
    };

    struct HostMesh
    {
        std::vector<Vertex> strip; // one triangle strip, the triangles joined by degenerate ones
        uint64_t meshKey = 0;
        uint64_t texture = 0;      // a host texture (uploadPicture), 0: the mesh is left out
        bool blend = false;
        bool cutout = false;       // alpha tested (setDecalNearer's blended meshes: these too)
    };

    struct HostModel
    {
        std::string name;
        std::vector<HostMesh> meshes;
        size_t textureBytes = 0;
        // console models whose geometry this model holds as well (the names addCovered was given): the other version joined them
        // into this one. They are left out while this model is drawn, or the same wall or roof would be drawn twice and fight
        std::vector<std::string> holds;
        // a decal model (posters, graffiti, signs over a coplanar wall): drawn setDecalNearer's units nearer
        bool decal = false;
        // light laid over the world (a glow, a beam, a patch of sun) without vertex colours of its own: the caller gives it the
        // console model's, which say how strong it is
        bool plainLight = false;
        bool nights = false; // its vertices have a colour by night as well (Vertex::night)
    };

    // a host texture for native draws: at most `side` pixels a side (0: what the graphics chip takes), with mips; returns its key
    uint64_t uploadPicture(core::rw::teximage::Image image, uint32_t side = 0);
    // pictures uploadPicture made that nothing draws any more. Any thread
    void releasePictures(const std::vector<uint64_t> &keys);
    // a mesh of a model file, its colours scaled by `colourScale` (the console's vertex colours are about half the host's)
    // `nights`: a colour by night for each of the mesh's vertices (R | G << 8 | B << 16, scaled like the others), or nothing
    HostMesh meshOf(const nif::Mesh &mesh, uint64_t texture, float colourScale, const std::vector<uint32_t> &nights);

    // The vertices of a console model whose batches hold a position (V3-16, 1/128), a texture coordinate and two colours (V4-5), one
    // by day and one by night. Empty when it is made another way
    struct DiscVertex
    {
        float pos[3];
        uint8_t day[3], night[3];
    };
    std::vector<DiscVertex> dayAndNight(const uint8_t *file, size_t size);
    // What the night makes of a host mesh's colours: each vertex's colour times (night / day) of the console model's vertex nearest to
    // it. `disc` as dayAndNight gives it, sorted by nightsOrder()
    void nightsOrder(std::vector<DiscVertex> &disc);
    std::vector<uint32_t> nightsOf(const nif::Mesh &mesh, const std::vector<DiscVertex> &disc);
    // For a sign or a lamp that shines by itself: the mesh's colours by day become the console model's. Returns those by night
    std::vector<uint32_t> ownLights(nif::Mesh &mesh, const std::vector<DiscVertex> &disc);

    using Loader = std::function<std::shared_ptr<const HostModel>(std::string &why)>;
    // Runs `job` on the models' one loading thread (made at the first call), after the jobs before it.
    void runOnLoadingThread(std::function<void()> job);
    // `load(why)`, an exception (a file that cannot be read, no memory) made into nullptr + why
    template <class Model>
    std::shared_ptr<const Model> loadCatching(const std::function<std::shared_ptr<const Model>(std::string &)> &load, std::string &why)
    {
        try
        {
            return load ? load(why) : nullptr;
        }
        catch (const std::exception &x)
        {
            why = x.what();
            return nullptr;
        }
    }
    // Models to draw instead: `keys` are the console model's firstBatchKeys (the first one draws the host model, every one leaves
    // its console mesh out), `load` makes the host model on the loading thread.
    void addModel(const std::string &name, const std::vector<uint64_t> &keys, Loader load);
    size_t modelCount();
    // The host models `which` names are loaded again (their pictures changed: a season): the console models are drawn until each is
    // ready. The old one is freed a little later, on the loading thread. Any thread
    void loadAgain(const std::function<bool(const std::string &name)> &which);
    // A console model the other version has no model of its own for (`keys`: its firstBatchKeys). When a loaded host model names
    // it in its `holds`, it is left out while that host model is being drawn around it (findBatch).
    void addCovered(const std::string &name, const std::vector<uint64_t> &keys);
    bool isCovered(const std::string &name); // was given to addCovered

    // A native renderer's batch that starts a mesh (MSCAL): what to do with it and with the batches that continue the mesh.
    struct Hit
    {
        const HostModel *model = nullptr; // ready: draw this (when `first`) and leave the batch out
        bool first = false;
        bool covered = false; // a host model drawn now holds this console model: leave the batch out, draw nothing
    };
    // `window`: the batch's window matrix (k[row * 4 + column], rows the model's x, y, z, 1). A covered console model is only left
    // out when its origin lies inside the box of the host model holding it, as both windows place them (the model may stand
    // elsewhere too)
    // Console models with the same geometry share keys: a later mesh goes with the model whose first mesh came just before it with
    // the same window matrix, a first mesh starts its model (of two firsts, the model added first)
    Hit findBatch(uint64_t key, const float *window);
    void setDrawing(bool on); // off: every console model is drawn again (the loaded ones stay loaded)
    // Z24 units a HostModel::decal, and a blended mesh of any host model (a poster or a stain over its own wall), come nearer
    // (gs_hw_host.h kGsNativeNearerSlot); 0, the default: as drawn
    void setDecalNearer(float decalModels, float blendedMeshes);
    // The console's model instead of this host model (to find which one draws something). Returns how many have the name
    size_t setOne(const std::string &name, bool on);
    void setNights(bool on);   // off: the colours by day at night too
    void setCovering(bool on); // off: covered console models are drawn as well (the fight over the same surfaces comes back)
    void setKeysByModel(bool on); // off: a shared key is only the model's that was added first (the old way)
    // the keys several console models share, after the models were added: how many, of which kind, how many models they touch
    std::string sharedKeys();

    // Draws `model`. `constants`: the batch's VcsWorld constants as the caller would draw it (window and texture matrix 0..27,
    // fog 40..43, clip rows 44..59); `colour`: per lane the factor the batch's vertex colours get (28..31). prim: the batch's
    // TRISTRIP | IIP and FGE bits.
    // `night`: how much of the colours by night (0 to 1), for a model that has them
    bool submit(GS &gs, const HostModel &model, const float *constants, const float *colour, uint64_t prim, float night = 0.0f);

    // what was loaded, drawn, left out (for a control command)
    std::string report();
}
