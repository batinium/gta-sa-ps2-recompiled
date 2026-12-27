// [core] Skinned models of another version of a game (a host mesh in its bind pose, host textures) drawn on a console person or piece
// of clothing, moved by the console's own bones: no skeleton, bone names or game address needed.
//
// The console model is a stand-in: a copy of a console model of the same kind (a person of the same build, a shirt with the same
// sleeves), made by an import tool, whose vertex positions carry a mark in their lowest bits (markPosition): which stand-in it is and which of
// its vertices. A native renderer that skins a batch knows, for each vertex, its bind position and the matrix its bones give it
// (the weighted sum) and its lit colour. Each marked vertex is noted here; once every marked vertex of the stand-in was seen in one
// draw of it, the host mesh is made: each host vertex goes with the matrix and colour of the stand-in vertex nearest to it in the bind
// pose (worked out once, from the first complete draw). The stand-in's own batches are left out while the host model is ready.
//
// The mark costs at most 4095 units in the last place of a float (half a millimetre on a person): the stand-in looks the same.
#pragma once

#include "core/models/swap.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace core::skintransfer
{
    // the mark in a vertex's position words: up to 255 stand-ins of up to 65535 vertices
    constexpr uint32_t kMostStandIns = 255u, kMostVertices = 65535u;
    void markPosition(uint32_t standIn, uint32_t index, uint32_t xyz[3]);
    bool readMark(const uint32_t xyz[3], uint32_t &standIn, uint32_t &index);

    struct HostMesh
    {
        std::vector<float> bind;      // x y z per vertex, the bind pose in the stand-in's space
        std::vector<float> uvs;       // u v per vertex
        std::vector<uint32_t> strip;  // vertex indices: one triangle strip, joined by degenerate triangles
        uint64_t texture = 0;         // a host texture (core::modelswap::uploadPicture)
        bool blend = false;
    };
    struct HostModel
    {
        std::string name;
        std::vector<HostMesh> meshes;
        size_t textureBytes = 0;
    };
    using Loader = std::function<std::shared_ptr<const HostModel>(std::string &why)>;

    // How the host's bind pose lies in the stand-in's space: the two versions may face another way about the up axis (z) and put
    // the origin elsewhere (the PC version at the feet, the console at the hips). Found by trying the four quarter turns and heights
    // from -2 to +2, then moving the host to its nearest stand-in vertices a few times; `cost`: the mean distance left.
    struct Placement
    {
        int turn = 0;      // quarter turns about z: (x, y) -> (-y, x) each
        float move[3] = {}; // added after the turn
        float cost = 0.0f;
        void apply(const float *in, float *out) const;
    };
    // A stand-in: `vertices` marked vertices (indices 0 .. vertices - 1), the host model made by `load` on a loading thread the first
    // time the stand-in is seen. `fixed`: how the host's bind pose lies in the stand-in's space when that is known (clothes of one
    // skeleton); none: found by align() from the first complete draw. Before the game draws.
    void addStandIn(uint32_t standIn, const std::string &name, uint32_t vertices, Loader load, const Placement *fixed = nullptr);
    size_t standInCount();

    // One vertex of a batch, as a native renderer skinned it
    struct Seen
    {
        uint32_t index = 0;
        float bind[3] = {};   // its position words as floats (the mark is in the noise)
        float matrix[12] = {}; // rows x, y, z, translation of the bones' weighted sum (3 lanes each)
        uint8_t colour[4] = {};
    };
    // What to do with a batch whose first vertex is marked as `standIn`
    struct Take
    {
        bool known = false;   // a stand-in of ours
        bool leaveOut = false; // the host model is ready: leave the batch out
        // filled when this batch completed a draw of the stand-in: the host model's vertices this time (32-byte world vertices),
        // one strip per mesh
        struct Draw
        {
            const core::modelswap::Vertex *vertices = nullptr;
            uint32_t count = 0;
            uint64_t texture = 0, key = 0;
            bool blend = false;
        };
        std::vector<Draw> draws;
    };
    // `person`: something that is the same for every batch of one draw of a person and differs between two (its window matrix's
    // hash): a new one starts a new draw. Called on the drawing thread only.
    Take noteVertices(uint32_t standIn, uint64_t person, const Seen *vertices, uint32_t count);

    Placement align(const std::vector<float> &host, const std::vector<float> &standIn);

    void setStandInsDrawn(bool on);
    std::string report();
}
