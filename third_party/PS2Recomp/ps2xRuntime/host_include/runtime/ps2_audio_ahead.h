#pragma once
// [gta-recomp] Host side only: not part of what a game pack is built against.

// Whether the IOP has to wait for the wall clock: `extraMs` + the lead (ps2AudioProducedAheadMs) is over `maxMs`. A lead over a second is
// not the small drift this is for but a jump of the IOP's clock (a wait inside a call): holding the IOP for as long left the game waiting
// for its answers for minutes. The lead is let go instead: the IOP goes on from where its clock is, so nothing sounds twice; what it mixed
// in the jump never reached the device (the ring drops it). PS2X_IOP_LET_GO=0: held, as before. IOP thread, or the game thread without one.
bool ps2AudioAheadOver(double extraMs, double maxMs);
