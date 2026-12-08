// Single implementation of the audio decoders shared by CLEO audio streams and sound mods.
#define DR_MP3_IMPLEMENTATION
#define DR_WAV_IMPLEMENTATION
#include "../../third_party/audio_decoders/dr_mp3.h"
#include "../../third_party/audio_decoders/dr_wav.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "../../third_party/audio_decoders/stb_vorbis.c"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
