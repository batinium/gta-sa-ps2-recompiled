// [sa] CLEO audio streams (0AAC-0AAF, 0AB9, 0ABB, 0ABC, 0AC0-0AC5): mp3 / wav / ogg files of a mod, decoded while they
// play and mixed into the game's sound output on the host (ps2AudioSetExtraMixer), at the player's master volume.
// 3D streams follow a position or an entity: the volume falls off with the distance to the player (full within 5 m,
// silent beyond 100 m; set by the CLEO layer once per frame). SA_CLEO_AUDIO=0: streams load but stay silent.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace gtasa::cleo::audio
{
    // a new stream (stopped); 0 on failure (err set). owner: the script, for cleanup when it ends.
    int load(const std::filesystem::path &file, bool is3d, const void *owner, std::string &err);
    // CLEO states: 0 stop (rewind), 1 play, 2 pause, 3 resume
    void setState(int h, int state);
    int state(int h); // CLEO's answer: -1 stopped, 1 playing, 2 paused
    void remove(int h);
    void removeOwner(const void *owner);
    void removeAll();
    float lengthSeconds(int h);
    void setVolume(int h, float v);
    float volume(int h);
    void setLooped(int h, bool loop);
    bool valid(int h);
    bool is3d(int h);
    // 3D: what the stream follows (kind 0 coordinates, 'c' ped, 'v' vehicle, 'j' object) and the distance gain the layer computed
    void setSource(int h, int kind, uint32_t handle, float x, float y, float z);
    struct Source
    {
        int handle, kind;
        uint32_t entity;
        float x, y, z;
    };
    void forEach3d(void (*fn)(const Source &, void *), void *ctx);
    void setDistanceGain(int h, float g);
    size_t count();
}
