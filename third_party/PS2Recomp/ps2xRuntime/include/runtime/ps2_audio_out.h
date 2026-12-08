// [gta-recomp] Host audio output for the emulated SPU2 (48 kHz stereo). PS2X_AUDIO=0 disables it.
#pragma once

#include <cstdint>

void ps2AudioInit();     // after platform::init (main thread)
void ps2AudioPush(const int16_t *stereo, uint32_t frames); // any thread
void ps2AudioShutdown(); // before platform::shutdown
float ps2AudioQueuedMs();          // audio waiting to be played (perf overlay)
uint64_t ps2AudioUnderrunCount();  // underruns since start

// [gta-recomp] The player's audio settings (any thread, applied from the next audio callback): gains 0..1 for the
// whole output and for movie sound, the output mode (0 stereo, 1 mono, 2 left and right swapped), and a mute that
// keeps everything running (the window in the background).
void ps2AudioSetVolume(float master, float movies);
void ps2AudioSetOutputMode(int mode);
void ps2AudioSetMuted(bool muted);
bool ps2AudioMuted(); // [gta-recomp] the mute as last set (tests: the both-cities background game)

// [gta-recomp] Movie sound (a game's movies played natively): 48 kHz stereo frames mixed into the output 1:1, on top of
// the SPU2. ps2AudioMovieActive: false when there is no audio output (muted / hidden runs) - the player keeps time
// itself then. Push returns the frames taken (the ring holds 1 s); Played counts the frames mixed since the last
// Reset, which also drops what is queued.
bool ps2AudioMovieActive();
uint32_t ps2AudioMoviePush(const int16_t *stereo, uint32_t frames);
uint64_t ps2AudioMoviePlayed();
uint32_t ps2AudioMovieQueued();
void ps2AudioMovieReset();

// [sa] A host mixer of the game layer, called on the audio thread with each output block after the SPU2 and movie sound
// (48 kHz interleaved stereo, add into `stereo`), before the player's volume. nullptr removes it.
void ps2AudioSetExtraMixer(void (*mix)(int16_t *stereo, uint32_t frames));

// [sa] The SPU2's output written to a 48 kHz stereo 16-bit wave file for a stretch of a running game (the control command
// `audio dump FILE` / `audio dump stop`; PS2X_AUDIO_DUMP does the same from the start). Start returns false when the file
// cannot be created; Stop returns the frames written. Before the host mixers (CLEO audio) and the player's volume.
bool ps2AudioDumpStart(const char *path);
uint32_t ps2AudioDumpStop();

// [sa] The gameplay recording's tap (src/game/sa_record.cpp): each finished output block - 48 kHz interleaved stereo, as
// the device gets it (after the volume) - on the audio thread, read-only. It must not block. nullptr removes it.
void ps2AudioSetTap(void (*tap)(const int16_t *stereo, uint32_t frames));

// [gta-recomp] Milliseconds of sound the SPU2 has produced beyond the wall clock since its first sample (negative =
// behind). The IOP is held back while this is large (ps2_runtime.cpp advanceIopEeCycles).
double ps2AudioProducedAheadMs();
