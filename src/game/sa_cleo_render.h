// [sa] CLEO+ "render objects": a model a script puts on a bone of a person (a phone in the hand, a cigarette, an umbrella, a bag). The PC plug-in
// draws such a model itself, every frame, at the bone's matrix. Here it is a real object of the game (made by the script command that makes
// objects), without collision and without physics, and this file puts its matrix on the bone every frame: the world, the draw distance and
// the light are the game's own. The bone's matrix is the one the person was drawn with last (sa_addr.h kHAnimInSkin).
// Commands: 0E2E / 0F02 (make), 0F04 (make, on an object), 0E2F (delete), 0E30 (auto hide, left out), 0E31 (visible), 0E37 (scale).
// SA_CLEO_RENDER=0: off, nothing is drawn (as before). Docs: docs/CLEO.md "Urbanize".
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace gtasa::cleo::render
{
    struct Spec
    {
        uint32_t ped = 0;   // the script's handle of the person (or of the object, kind 'j')
        char kind = 'c';    // [sa] 'c' a person's bone, 'j' an object (0F04: a thing on a table)
        uint32_t model = 0; // the game's model of the object
        uint32_t bone = 0;  // the bone's id (RenderWare's node id: 5 head, 24 right hand ...)
        float offset[3] = {}, rotation[3] = {}; // in the bone's space; the rotation in degrees
    };
    bool renderOn();
    // the creating command is about to run / has run: `handle` is the object it made, ~0 when it made none
    void stageRender(const Spec &s);
    bool renderStaged();
    void bindRender(uint32_t handle);

    bool isRenderObject(uint32_t handle);
    void setObjectVisible(uint32_t handle, bool on);
    void setObjectScale(uint32_t handle, float x, float y, float z);
    void dropRender(uint32_t handle); // the object is deleted by the script: forget it

    // one thing the frame job does for the game, in this order: `before` (host work), then the guest function fn(a0), or the script
    // command `command` with a0 as its operand
    struct Call
    {
        uint32_t fn = 0, a0 = 0;
        uint16_t command = 0;
        std::function<void()> before;
    };
    void prepareRender(); // once per frame, game thread: where every object should be, as calls
    bool nextRenderCall(Call &c);
    bool renderPending();
    void forgetRender(); // a game was loaded
    std::string renderSummary(); // how many objects and what the last frame did
    std::string renderDetail();  // and the first few, one by one (`cleo render`)

    // the bone matrix rows of a person (right, up, at, position) as last drawn; false when the person has no such bone
    bool boneMatrixOf(uint32_t ped, uint32_t bone, float m[4][3]);
    bool boneNearPed(uint32_t ped, const float bone[4][3]);
    bool entityMatrixOf(uint32_t entity, float m[4][3]); // [sa] an entity's own matrix rows (0F04: a thing on an object)
    // object matrix of a bone matrix, an offset and a rotation in degrees (and a scale): rows right, up, at, position
    void composeOnBone(const float bone[4][3], const float offset[3], const float rotation[3], const float scale[3], float out[4][3]);
}
