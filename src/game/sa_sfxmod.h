// [sa] Sound mods (docs/MODS.md "Sounds"): sound effects of the game's sound banks replaced by loose .wav / .ogg / .mp3
// files in the PC game's layout (`GENRL/Bank_096/sound_001.wav`), without converting them to the console's ADPCM.
//
// The game keeps playing its own sounds: the bank is loaded into SPU RAM and every voice is keyed on, pitched, enveloped,
// looped and ended as on the console (the game reads those states back). At each key-on the emulated SPU2 asks this layer
// what the voice starts to play: the first bytes at the voice's start address are matched against an index of the disc's
// banks (AUDIO/CONFIG/BANKLKUP.DAT, AUDIO/SFX/<pak>01.PAK, read once on a worker), and when a mod replaces that sound the
// voice takes its sample from the mod's PCM instead of the ADPCM: resampled on the host to the voice's pitch (pitch
// 0x1000 * disc rate / 48000 plays the file at its own rate), the game's envelope and volumes applied on top. Sounds that
// loop on the disc (engines) loop the file (its `smpl` loop if it has one, else from the disc loop point by time); a file
// longer than a one-shot disc sound plays on after the voice ended ("tail", SA_SFXMOD_TAIL=0: cut at the disc length).
//
// PC bank numbering: `Bank_N` is the disc bank N-1 of that pak (1-based on PC, the order is the same), `sound_M` sound
// M-1. A file is decoded on the worker when its sound is first keyed on (that first play is the disc's), with the rest of
// its bank; decoded PCM is kept up to a budget (SA_SFXMOD_BUDGET_MB, default 96) and the least recently played sounds that
// no voice plays are dropped. `mods reload` swaps files: voices playing an old one finish it.
// SA_SFXMOD=0: off (audio files are reported as unsupported, the old behaviour). Control command `sfxmod`.
#pragma once

namespace sa::sfxmod
{
    // before the mods folder is first scanned: .wav / .ogg / .mp3 in a bank layout become sound mods
    void registerFormats();
    // after gtasa::mods::install: the worker, the SPU2 key-on hook and the `sfxmod` control command
    void install();
}
