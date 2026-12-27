// [sa] CJ's clothing shapes from a PC mod's player.img .dff (docs/MODS.md "CJ's clothes").
//
// The game builds CJ from the worn pieces itself (CLOTHES.NM): per piece it takes three shapes (frames Normal, Fat, Ripped), mixes
// them vertex by vertex with CJ's fat and muscle, joins the pieces, maps each piece's bones by their HAnim ids to the player's and
// uses the player's own rest pose. Pieces are plain RenderWare geometry on the console too, so a PC piece only has to be written in
// the form of the disc's piece it replaces: the disc piece gives everything the game looks up (frames, skeleton, material, rest pose), the
// PC file the vertices, triangles and weights.
// What the game does not check, and would stop or draw garbage on, is checked here: three shapes with the same vertices, normals,
// valid indices, bones the piece's skeleton has. No game code, no runtime: tools/tests/clothestex_test.cpp builds it with core/rw/rwpc.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sa::clothes
{
    // `disc`: the piece as PLAYER.IMG holds it (padding after it allowed), `pc`: the mod's file, `most`: the bytes the game can stream.
    // true: `out` is the piece to serve, `note` what a player may want to know ("1057 vertices"); false: `note` says why not.
    // A PC file without all three shapes, or with shapes that do not go together, gives its normal one for every build.
    bool convertPiece(const std::vector<uint8_t> &disc, const std::vector<uint8_t> &pc, size_t most, std::vector<uint8_t> &out, std::string &note);
}
