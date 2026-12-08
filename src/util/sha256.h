// [sa] SHA-256 (FIPS 180-4), streaming, header-only standard C++ (next to sha1.h). ONE copy here: the update check
// (update_apply.cpp: sha256Hex / sha256File) and the launcher's pack check (launcher/model/pack_status.cpp) use it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace sa_util
{
    class Sha256
    {
    public:
        // more bytes of the message
        void update(const uint8_t *p, size_t n)
        {
            m_total += n;
            while (n > 0)
            {
                const size_t take = std::min(n, sizeof(m_buf) - m_used);
                std::memcpy(m_buf + m_used, p, take);
                m_used += take, p += take, n -= take;
                if (m_used == sizeof(m_buf))
                    block(m_buf), m_used = 0;
            }
        }

        // the hash as 64 lower case hex digits (call once, at the end)
        std::string hex()
        {
            const uint64_t bits = m_total * 8;
            const uint8_t pad = 0x80;
            update(&pad, 1);
            const uint8_t zero = 0;
            while (m_used != 56)
                update(&zero, 1);
            uint8_t len[8];
            for (int i = 0; i < 8; ++i)
                len[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
            update(len, 8);
            static const char *digits = "0123456789abcdef";
            std::string out;
            for (uint32_t v : m_h)
                for (int s = 28; s >= 0; s -= 4)
                    out += digits[(v >> s) & 15];
            return out;
        }

    private:
        static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

        // the one SHA-256 (moved here from update_apply.cpp and launcher/model/pack_status.cpp)
        void block(const uint8_t *p)
        {
            static const uint32_t k[64] = {
                0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
                0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
                0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
                0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
                0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
                0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
            uint32_t w[64];
            // the message schedule and rounds (src/game/sa_trainer_quest.inc uses this class too)
            for (int i = 0; i < 16; ++i)
                w[i] = static_cast<uint32_t>(p[i * 4]) << 24 | static_cast<uint32_t>(p[i * 4 + 1]) << 16 | static_cast<uint32_t>(p[i * 4 + 2]) << 8 |
                       static_cast<uint32_t>(p[i * 4 + 3]);
            for (int i = 16; i < 64; ++i)
            {
                const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            uint32_t a = m_h[0], b = m_h[1], c = m_h[2], d = m_h[3], e = m_h[4], f = m_h[5], g = m_h[6], hh = m_h[7];
            for (int i = 0; i < 64; ++i)
            {
                const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
                const uint32_t ch = (e & f) ^ (~e & g);
                const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
                const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
                const uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
                const uint32_t t2 = S0 + mj;
                hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
            }
            m_h[0] += a, m_h[1] += b, m_h[2] += c, m_h[3] += d, m_h[4] += e, m_h[5] += f, m_h[6] += g, m_h[7] += hh;
        }

        uint32_t m_h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        uint8_t m_buf[64];
        size_t m_used = 0;
        uint64_t m_total = 0;
    };

    // the SHA-256 of `size` bytes as 64 lower case hex digits
    inline std::string sha256Hex(const void *data, size_t size)
    {
        Sha256 s;
        s.update(static_cast<const uint8_t *>(data), size);
        return s.hex();
    }
}
