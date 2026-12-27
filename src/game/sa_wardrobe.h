// [sa] The trainer's Wardrobe (F5 > Player > Wardrobe): CJ's haircut, clothes and tattoos from anywhere, not only in a shop.
//
// The list of pieces per body part is read from the game's own price list (DATA/SHOPPING.DAT as the game reads it, mods
// included): texture name, GXT key of the name, model name, body part. The names shown are the game's own texts (the shops'
// signs). A piece is put on with the script commands the shops use, GIVE_PLAYER_CLOTHES (0784) with the keys of the texture
// and the model, then BUILD_PLAYER_MODEL (070D) builds CJ again. The game keeps the clothes in the player's CPedClothesDesc
// (player data + 4: 10 model keys at +0, 18 texture keys at +0x28), which is saved with the game as always.
// Control channel: `trainer wardrobe ...` (sa_wardrobe.cpp command()). SA_TRAINER_WARDROBE=0 removes the page.
#pragma once

#include "game/sa_trainer_world.h"

#include <functional>
#include <string>
#include <vector>

namespace gtasa::trainer::wardrobe
{
    // pages (the world module's Page entries kWardrobe ... map to these)
    enum Page { kHome = 0, kSlot, kTattoos, kOutfits };

    bool wardrobeEnabled();
    const char *wardrobePageTitle(int page, int arg);
    void buildWardrobePage(int page, int arg, std::vector<world::Row> &rows);
    // every piece of the game's price list, for whoever needs the list itself (sa_net_look.cpp); empty: no list (yet)
    struct ListedPiece
    {
        int part;
        std::string texture, shape; // the names; a tattoo has no shape
        uint32_t textureKey, shapeKey;
        bool plain; // what CJ wears there with nothing chosen
    };
    std::vector<ListedPiece> listedPieces();
    void install(); // after the trainer's frame hook: the frame step that builds CJ again after a change
    // ---- the same pieces for another screen (sa_net_create.cpp): without the trainer's own rules about when. Body parts 0 to 17: torso, haircut,
    // legs, shoes, tattoos 4 to 12, necklace, watch, glasses, hat, costume. A piece: its place in the part's list, -1 none, -2 not in the list.
    constexpr int kBodyParts = 18;
    bool pieceListRead();
    int piecesFor(int part);
    int plainPiece(int part);                     // what CJ wears there with nothing chosen (torso, haircut, legs, shoes), -1: nothing
    int pieceWorn(int part);                      // what the game holds
    std::string pieceLabel(int part, int piece);  // the game's own name, in the player's language
    const char *bodyPartLabel(int part);              // English
    int32_t pieceKey(int part, int piece);        // the shop's number for it, 0: none
    void putPieceOn(int part, int piece);         // CJ is built again a moment after the last one
    void buildAgain();
    bool building();                              // what was put on does not show yet
    // `trainer wardrobe ...`; false: not this verb
    bool command(const std::string &verb, const std::string &rest, const std::function<void(const std::string &)> &reply);
}
