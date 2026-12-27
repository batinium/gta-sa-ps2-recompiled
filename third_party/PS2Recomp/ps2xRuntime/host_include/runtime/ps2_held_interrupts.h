// [bully] Interrupts while a hook holds the checkpoints back (EeScheduler::deferCheckpoints). A guest function called under it may wait
// in a loop for what an interrupt handler does; handlers run at checkpoints, so it would wait for ever. EE executor thread only.
#pragma once

#include "ps2_runtime.h"

bool ps2CheckpointsHeld(EeScheduler &scheduler);

// The interrupt handler queued first (dispatchIrq, dispatchIrqHandler) runs here, to its end, on the interrupts' own stack and
// registers. No thread is changed and nothing else queued is taken. false: none waits, no checkpoints are held back, or the game
// is not in a plain thread now.
bool ps2RunQueuedInterrupt(uint8_t *rdram, PS2Runtime *runtime);
