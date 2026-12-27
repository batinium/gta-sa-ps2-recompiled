// [core] The static meshes of a Gamebryo model file (.nif, file version 20.3.0.9, user version 0: Gamebryo 2.3), little- or
// big-endian. What a host renderer needs to draw the model in place of a console one: positions in the model's space, one set of
// texture coordinates, vertex colours, triangles, and per mesh its base texture's file name and alpha flags.
//
// Read: NiNode (the transforms below the model's top node), NiTriShape / NiTriStrips with NiTriShapeData / NiTriStripsData,
// NiTexturingProperty (base texture only), NiSourceTexture, NiAlphaProperty. Skinned meshes (NiSkinInstance) are left out and counted,
// or read in their bind pose (Read::skinned: the shape's own transform, as for a static mesh); hidden ones are left out and counted. Format reference: niftools' nif.xml (public, read only).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace core::nif
{
    struct Mesh
    {
        std::string name;
        std::vector<float> positions; // x y z per vertex, in the model's space (node transforms applied)
        std::vector<float> uvs;       // u v per vertex (0 when the mesh has none)
        std::vector<uint32_t> colours; // R | G << 8 | B << 16 | A << 24 per vertex (white when the mesh has none)
        std::vector<uint32_t> triangles; // three vertex indices each
        std::string texture;         // the base texture's file name as written (a path, or a name), empty when none
        int textureBlock = -1;       // its NiSourceTexture block (the file's own pixels: `embedded`)
        bool embedded = false;       // the texture's pixels are in this file
        bool blend = false;          // NiAlphaProperty: alpha blending on
        bool alphaTest = false;      // NiAlphaProperty: alpha test on, with `alphaRef` (0..255)
        uint8_t alphaRef = 0;
        bool skinned = false;        // moved by bones (NiSkinInstance): positions are its bind pose (read only with Read::skinned)
    };

    struct Model
    {
        std::vector<Mesh> meshes;
        int skinned = 0, hidden = 0, unread = 0; // meshes left out
        float radius = 0.0f;                     // of all positions around the model's origin
        // the file's text table as written: the names of its nodes, meshes, materials and pictures. A model joined from others
        // keeps their names there ("Other_Model", "Other_Model:12"), also when its parts were renamed
        std::vector<std::string> names;
    };

    struct Read
    {
        bool skinned = false; // skinned meshes too, in their bind pose (otherwise left out and counted in Model::skinned)
    };
    // false + why when it is not a Gamebryo 20.3.0.9 file or its blocks do not fit together
    bool readModel(const uint8_t *data, size_t size, Model &out, std::string &why, Read how = Read());
}
