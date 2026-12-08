// [sa] Overlays drawn at the picture's moment (docs/PS2RECOMP_PATCHES.md): the boxes / labels the host draws over cars and
// peds (F3 Target and Boxes pages, the aim health bar) read the camera and the entities from guest RAM when the UI draws. The
// game thread is a frame or more ahead of the picture by then (the GS pipeline; with the frame interpolation the picture is
// a blend of the previous game frame and the newest), so the labels sat where the cars WOULD be, not where they are drawn:
// they swam a little ahead / behind a moving car or a turning camera. Now CCamera::Process (the end of the game frame's
// update, before it is drawn) records the camera and the matrices of the entities the overlays asked for, with the frame's
// game time stamp; the UI finds the two recorded frames around the game time the picture shows (gsHwShownStampNs) and
// blends them as the renderer does. SA_OVERLAY_SYNC=0: the live reads, as before (nothing hooked).
// Control command: `overlaysync [reset]` (how far the live state led the picture, the on-screen difference to it), `overlaysync
// use 0|1` (draw from the live read / the picture's frames: an A/B in one run), `overlaysync cam 0|1` (SA_OVERLAY_CAM_MATRIX).
#pragma once

#include "game/sa_camview.h"

#include <cstdint>
#include <string>

class PS2Runtime;

namespace gtasa::overlaysync
{
    // Main thread, after the ELF is loaded (after jitterrec::install: the CCamera::Process hooks chain).
    void install(PS2Runtime &runtime);
    bool syncActive();

    // Main thread, once a host frame before the overlays draw: picks the recorded frames around the picture now.
    void syncFrame();

    // The camera of the picture on screen; the live camera (camview::readView) when off or nothing recorded.
    camview::View shownView();
    // An entity's matrix as shown (rows right, forward, up, position); false: not recorded (read it live). Asks the recorder
    // to keep this entity from the next game frame on (the overlays ask every host frame for what they draw).
    bool shownRows(uint32_t ent, float m[4][3]);
    // The position row only (shownRows()[3]).
    bool shownPosition(uint32_t ent, float p[3]);

    // `overlaysync`: counters since the last reset.
    std::string report(bool reset);
}
