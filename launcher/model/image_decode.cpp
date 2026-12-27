#include "image_decode.h"

// stb_image, only the three formats release notes carry, only from memory, never a file; dimensions limited before decoding
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 8192
#include "../../third_party/stb/stb_image.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace launcher::images
{
    uint8_t *decodePixels(const std::string &bytes, size_t maxPixels, bool allowGif, int &width, int &height)
    {
        if (bytes.empty() || bytes.size() > (1u << 30))
            return nullptr;
        const auto *data = reinterpret_cast<const stbi_uc *>(bytes.data());
        const int len = int(bytes.size());
        const bool png = bytes.size() >= 8 && bytes.compare(0, 8, "\x89PNG\r\n\x1a\n", 8) == 0;
        const bool jpeg = bytes.size() >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff;
        const bool gif = allowGif && bytes.size() >= 6 && (bytes.compare(0, 6, "GIF87a") == 0 || bytes.compare(0, 6, "GIF89a") == 0);
        if (!png && !jpeg && !gif)
            return nullptr;
        int w = 0, h = 0, channels = 0;
        if (!stbi_info_from_memory(data, len, &w, &h, &channels) || w < 1 || h < 1 ||
            w > 8192 || h > 8192 || uint64_t(w) * uint64_t(h) > maxPixels)
            return nullptr;
        const int expectedW = w, expectedH = h;
        uint8_t *pixels = stbi_load_from_memory(data, len, &w, &h, &channels, 4);
        if (!pixels || w != expectedW || h != expectedH)
        {
            stbi_image_free(pixels);
            return nullptr;
        }
        width = w;
        height = h;
        return pixels;
    }

    void freePixels(uint8_t *pixels) { stbi_image_free(pixels); }
}
