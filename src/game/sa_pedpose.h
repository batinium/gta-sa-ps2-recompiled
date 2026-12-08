// [sa] Posing a PC ped skeleton with the console ped's bones (docs/MODS.md "Peds"), as the PC game poses it.
//
// The PC game builds a ped's bone matrices from the model's OWN frame hierarchy: the animation gives each bone its local
// rotation (and the pelvis its place), the bone offsets (arm length, shoulder width, spine) are the model's. The console
// gives us its finished bone matrices instead (built with the console skeleton's offsets). This module takes each console
// bone's local rotation out of them (parent^-1 * bone, along the console hierarchy), then walks the PC hierarchy with those
// rotations and the PC model's own offsets. PC frames the console does not animate keep their rest pose under their parent;
// frames above the skeleton move rigidly with the first posed bone (the pelvis).
//
// Bones are rigid, so a console matrix that puts its bone at another distance from its parent than the console's rest
// skeleton does (or squashes it to nothing) does not hold this ped's bone: some palette slots read that way in the game
// (both clavicles and the right thigh standing, the face bones of the dead). Such a bone keeps its rest pose under its
// parent, and its children take their rotation relative to the nearest ancestor that read right.
// No game code, no runtime: tools/ped_pose_check.py builds it alone with sa_rwpc.cpp.
#pragma once

#include "game/sa_rwpc.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace sa::pedpose
{
    using rwpc::Mat;

    struct Rig
    {
        // a posed ancestor bone a bone can take its rotation from (nearest first)
        struct Anc
        {
            int slot = -1, frame = -1; // its console palette slot, its PC frame (an ancestor of the bone's frame)
            float off[3] = {0, 0, 0};  // the PC offset from that frame to the bone (in its space)
            float restDist = 0;        // console rest skeleton: distance between the two bones
            float chainLen = 0;        // console rest skeleton: sum of the bone lengths between them
        };
        struct Node
        {
            int parent = -1;      // PC frame
            int slot = -1;        // console palette slot of the same HAnim node id (-1: the console does not pose it)
            int anchorSlot = -1;  // the nearest posed ancestor (anc[0]): its slot, its PC frame
            int anchorFrame = -1;
            std::vector<Anc> anc;
            Mat restLocal;        // the PC frame's rest pose under its parent
            Mat restLtm;          // the PC frame's rest pose relative to the clump root
        };
        std::vector<Node> frames;     // per PC frame (a parent before its children)
        std::vector<Mat> consoleRest; // per console slot: inverse of the console skin's inverse bind (the rest pose)
    };

    // slotOf(node id): the console palette slot that carries that bone (-1: not posed by the console)
    bool buildRig(const rwpc::Clump &pc, const rwpc::Clump &console, const std::vector<Mat> &consoleInvBind,
                  const std::function<int(int)> &slotOf, Rig &out);

    // palette[slot]: the console's matrix of that slot (live pose * inverse rest), valid[slot]: it read sane.
    // world: per PC frame, its posed matrix in the console skin's space. false: no bone posed (nothing to anchor to).
    // rejected (optional): per PC frame, 1 when its console bone read wrong (not rigid) and the rest pose was used.
    // checkRigid = false: every slot trusted (no length check). ownOffsets = false: a bone that read right keeps the console
    // bone's matrix whole (the console skeleton's proportions; a bone that read wrong then moves only its own vertices,
    // where with the PC offsets its rotation moves everything below it); true: the console rotations at the PC offsets.
    // everyTop ([sa] PEDTPOSE): every bone with no console-posed bone above it is posed whole (a disc ped whose skin does
    // not use the pelvis has three: the spine and both thighs) and the clump root follows the one of the lowest slot;
    // false = before: only the first in PC frame order, the others and all below them stayed in the bind pose (T-pose and
    // one leg walking when the PC file lists a thigh before the spine; legs stiff when it lists the spine first).
    bool pose(const Rig &rig, const std::vector<Mat> &palette, const std::vector<uint8_t> &valid, std::vector<Mat> &world,
              std::vector<uint8_t> *rejected = nullptr, bool checkRigid = true, bool ownOffsets = true, bool everyTop = true);
}
