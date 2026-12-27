// Bounded in-memory decoding shared by launcher images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace launcher::images
{
    // Returns top-down RGBA pixels or null. Free with freePixels.
    uint8_t *decodePixels(const std::string &bytes, size_t maxPixels, bool allowGif, int &width, int &height);
    void freePixels(uint8_t *pixels);
}
