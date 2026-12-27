#include "iop_sysclib.h"

#include "../core/iop_cpu.h"
#include "../core/iop_memory.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace ps2x::iop::detail
{
    IopSysclib::IopSysclib(IopMemory &memory) noexcept
        : m_memory(memory)
    {
    }

    // [gta-recomp] printf-style formatting of guest arguments (32-bit IOP: %d %i %u %x %X %o %c %s %p %%,
    // flags - + space # 0, width/precision incl. '*', length h/hh/l/ll/z/j/t).
    std::string formatGuest(const IopMemory &memory, const std::string &format, const std::function<uint32_t()> &nextArg)
    {
        std::string out;
        for (size_t i = 0; i < format.size(); ++i)
        {
            const char c = format[i];
            if (c != '%')
            {
                out.push_back(c);
                continue;
            }
            if (++i >= format.size())
                break;
            bool left = false, plus = false, space = false, alt = false, zero = false;
            for (;; ++i)
            {
                const char f = i < format.size() ? format[i] : '\0';
                if (f == '-') left = true;
                else if (f == '+') plus = true;
                else if (f == ' ') space = true;
                else if (f == '#') alt = true;
                else if (f == '0') zero = true;
                else break;
            }
            int width = 0;
            if (i < format.size() && format[i] == '*')
            {
                width = static_cast<int32_t>(nextArg());
                if (width < 0) { left = true; width = -width; }
                ++i;
            }
            while (i < format.size() && std::isdigit(static_cast<unsigned char>(format[i])))
                width = width * 10 + (format[i++] - '0');
            int precision = -1;
            if (i < format.size() && format[i] == '.')
            {
                ++i;
                precision = 0;
                if (i < format.size() && format[i] == '*')
                {
                    precision = static_cast<int32_t>(nextArg());
                    ++i;
                }
                while (i < format.size() && std::isdigit(static_cast<unsigned char>(format[i])))
                    precision = precision * 10 + (format[i++] - '0');
            }
            bool longLong = false;
            while (i < format.size() && std::strchr("hlLqjzt", format[i]))
            {
                if (format[i] == 'l' && i + 1 < format.size() && format[i + 1] == 'l')
                {
                    longLong = true;
                    ++i;
                }
                else if (format[i] == 'q' || format[i] == 'L')
                    longLong = true;
                ++i;
            }
            if (i >= format.size())
                break;
            const char conv = format[i];
            std::string body, prefix;
            switch (conv)
            {
            case 'd':
            case 'i':
            case 'u':
            case 'x':
            case 'X':
            case 'o':
            case 'p':
            {
                uint64_t value = nextArg();
                if (longLong)
                    value |= static_cast<uint64_t>(nextArg()) << 32u;
                bool negative = false;
                if (conv == 'd' || conv == 'i')
                {
                    const int64_t s = longLong ? static_cast<int64_t>(value) : static_cast<int64_t>(static_cast<int32_t>(value));
                    negative = s < 0;
                    value = negative ? static_cast<uint64_t>(-(s + 1)) + 1u : static_cast<uint64_t>(s);
                }
                const unsigned base = (conv == 'x' || conv == 'X' || conv == 'p') ? 16u : (conv == 'o' ? 8u : 10u);
                const char *digits = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
                if (value == 0u && precision != 0)
                    body = "0";
                for (uint64_t v = value; v != 0u; v /= base)
                    body.insert(body.begin(), digits[v % base]);
                if (precision >= 0 && body.size() < static_cast<size_t>(precision))
                    body.insert(0, static_cast<size_t>(precision) - body.size(), '0');
                if (negative) prefix = "-";
                else if (plus && (conv == 'd' || conv == 'i')) prefix = "+";
                else if (space && (conv == 'd' || conv == 'i')) prefix = " ";
                if ((alt && value != 0u && (conv == 'x' || conv == 'X')) || conv == 'p')
                    prefix += conv == 'X' ? "0X" : "0x";
                if (alt && conv == 'o' && body[0] != '0')
                    body.insert(body.begin(), '0');
                if (zero && !left && precision < 0 && width > 0 && prefix.size() + body.size() < static_cast<size_t>(width))
                    body.insert(0, static_cast<size_t>(width) - prefix.size() - body.size(), '0');
                break;
            }
            case 'c':
                body.push_back(static_cast<char>(nextArg()));
                break;
            case 's':
            {
                const uint32_t address = nextArg();
                body = address ? memory.readString(address, precision >= 0 ? static_cast<size_t>(precision) : 4096u) : "(null)";
                if (precision >= 0 && body.size() > static_cast<size_t>(precision))
                    body.resize(static_cast<size_t>(precision));
                break;
            }
            case '%':
                body = "%";
                break;
            default: // unknown conversion: keep it visible
                body = std::string("%") + conv;
                break;
            }
            const size_t length = prefix.size() + body.size();
            const size_t pad = width > 0 && length < static_cast<size_t>(width) ? static_cast<size_t>(width) - length : 0u;
            if (!left)
                out.append(pad, ' ');
            out += prefix;
            out += body;
            if (left)
                out.append(pad, ' ');
        }
        return out;
    }

    std::string formatGuestCall(const IopMemory &memory, const IopCpuState &cpu)
    {
        uint32_t next = 1u;
        return formatGuest(memory, memory.readString(cpu.gpr[4], 2048u), [&]() -> uint32_t {
            const uint32_t i = next++;
            return i < 4u ? cpu.gpr[4u + i] : memory.read32(cpu.gpr[29] + 4u * i);
        });
    }

    bool IopSysclib::dispatchImport(uint16_t ordinal, IopCpuState &cpu)
    {
        const uint32_t a0 = cpu.gpr[4];
        const uint32_t a1 = cpu.gpr[5];
        const uint32_t a2 = cpu.gpr[6];
        const auto setV0 = [&](uint32_t value)
        {
            cpu.gpr[2] = value;
        };
        const auto compare = [&](uint32_t lhs, uint32_t rhs, uint32_t count) -> int32_t
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint8_t left = m_memory.read8(lhs + i);
                const uint8_t right = m_memory.read8(rhs + i);
                if (left != right)
                    return static_cast<int32_t>(left) - static_cast<int32_t>(right);
            }
            return 0;
        };
        const auto copy = [&](uint32_t destination, uint32_t source, uint32_t count)
        {
            for (uint32_t i = 0; i < count; ++i)
                m_memory.write8(destination + i, m_memory.read8(source + i));
        };
        const auto appendString = [&](uint32_t destination, uint32_t source, std::optional<uint32_t> maxAppend = std::nullopt)
        {
            uint32_t destinationOffset = 0;
            while (m_memory.read8(destination + destinationOffset) != 0u && destinationOffset < (1u << 20))
                ++destinationOffset;

            uint32_t sourceOffset = 0;
            while (sourceOffset < (1u << 20) && (!maxAppend || sourceOffset < *maxAppend))
            {
                const uint8_t character = m_memory.read8(source + sourceOffset);
                m_memory.write8(destination + destinationOffset + sourceOffset, character);
                ++sourceOffset;
                if (character == 0u)
                    return;
            }
            m_memory.write8(destination + destinationOffset + sourceOffset, 0u);
        };

        switch (ordinal)
        {
        case 4: // setjmp - enough for callers which only test the initial return.
            setV0(0);
            return true;
        case 5: // longjmp, TODO bc w can do it without the BIOS jmp_buf ABI.
            setV0(a1 == 0u ? 1u : a1);
            return true;
        case 6:
            setV0(static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(a0))));
            return true;
        case 7:
            setV0(static_cast<uint32_t>(std::tolower(static_cast<unsigned char>(a0))));
            return true;
        case 8:
        case 9: // ctype table is optional for most IRXs.
            setV0(0);
            return true;
        case 10: // memchr
            for (uint32_t i = 0; i < a2; ++i)
            {
                if (m_memory.read8(a0 + i) == static_cast<uint8_t>(a1))
                {
                    setV0(a0 + i);
                    return true;
                }
            }
            setV0(0);
            return true;
        case 11:
            setV0(static_cast<uint32_t>(compare(a0, a1, a2)));
            return true;
        case 12:
            copy(a0, a1, a2);
            setV0(a0);
            return true;
        case 13:
        {
            std::vector<uint8_t> temporary(a2);
            for (uint32_t i = 0; i < a2; ++i)
                temporary[i] = m_memory.read8(a1 + i);
            (void)m_memory.writeRam(a0, temporary.data(), temporary.size());
            setV0(a0);
            return true;
        }
        case 14:
            for (uint32_t i = 0; i < a2; ++i)
                m_memory.write8(a0 + i, static_cast<uint8_t>(a1));
            setV0(a0);
            return true;
        case 15: // bcmp
            setV0(static_cast<uint32_t>(compare(a0, a1, a2)));
            return true;
        case 16: // bcopy(src,dst,n)
            copy(a1, a0, a2);
            setV0(0);
            return true;
        case 17:
            for (uint32_t i = 0; i < a1; ++i)
                m_memory.write8(a0 + i, 0u);
            setV0(0);
            return true;
        case 18: // prnt
            setV0(0);
            return true;
        case 19: // sprintf(buf, fmt, ...)
        case 42: // vsprintf(buf, fmt, va_list)
        {
            // [gta-recomp] Real formatting (upstream copied the format literally, so IRXs that build
            // paths like "\AUDIO\SET%s_PS.SDT;1" looked up the template). o32 varargs: a2, a3, then
            // the caller's stack from sp+16; a va_list is a pointer to consecutive 32-bit slots.
            const std::string format = m_memory.readString(a1, 4096u);
            uint32_t argIndex = 0;
            const uint32_t sp = cpu.gpr[29];
            const auto nextArg = [&]() -> uint32_t
            {
                const uint32_t i = argIndex++;
                if (ordinal == 42u)
                    return m_memory.read32(a2 + i * 4u);
                if (i == 0u)
                    return cpu.gpr[6];
                if (i == 1u)
                    return cpu.gpr[7];
                return m_memory.read32(sp + 16u + (i - 2u) * 4u);
            };
            const std::string out = formatGuest(m_memory, format, nextArg);
            (void)m_memory.writeRam(a0, out.c_str(), out.size() + 1u);
            setV0(static_cast<uint32_t>(out.size()));
            return true;
        }
        case 20:
            appendString(a0, a1);
            setV0(a0);
            return true;
        case 21: // strchr
        case 25: // index
        {
            const uint8_t needle = static_cast<uint8_t>(a1);
            for (uint32_t i = 0; i < (1u << 20); ++i)
            {
                const uint8_t character = m_memory.read8(a0 + i);
                if (character == needle)
                {
                    setV0(a0 + i);
                    return true;
                }
                if (character == 0u)
                    break;
            }
            setV0(0);
            return true;
        }
        case 22: // strcmp
            for (uint32_t i = 0; i < (1u << 20); ++i)
            {
                const uint8_t left = m_memory.read8(a0 + i);
                const uint8_t right = m_memory.read8(a1 + i);
                if (left != right)
                {
                    setV0(static_cast<uint32_t>(static_cast<int32_t>(left) - static_cast<int32_t>(right)));
                    return true;
                }
                if (left == 0u)
                    break;
            }
            setV0(0);
            return true;
        case 23: // strcpy
        {
            uint32_t i = 0;
            for (;; ++i)
            {
                const uint8_t character = m_memory.read8(a1 + i);
                m_memory.write8(a0 + i, character);
                if (character == 0u)
                    break;
            }
            setV0(a0);
            return true;
        }
        case 24: // strcspn
        {
            const std::string reject = m_memory.readString(a1, 4096u);
            uint32_t count = 0;
            for (; count < (1u << 20); ++count)
            {
                const char character = static_cast<char>(m_memory.read8(a0 + count));
                if (character == 0 || reject.find(character) != std::string::npos)
                    break;
            }
            setV0(count);
            return true;
        }
        case 26: // rindex
        case 32: // strrchr
        {
            const uint8_t needle = static_cast<uint8_t>(a1);
            uint32_t found = 0u;
            for (uint32_t i = 0; i < (1u << 20); ++i)
            {
                const uint8_t character = m_memory.read8(a0 + i);
                if (character == needle)
                    found = a0 + i;
                if (character == 0u)
                    break;
            }
            setV0(found);
            return true;
        }
        case 27:
            setV0(static_cast<uint32_t>(m_memory.readString(a0, 1u << 20).size()));
            return true;
        case 28:
            appendString(a0, a1, a2);
            setV0(a0);
            return true;
        case 29: // strncmp
            for (uint32_t i = 0; i < a2; ++i)
            {
                const uint8_t left = m_memory.read8(a0 + i);
                const uint8_t right = m_memory.read8(a1 + i);
                if (left != right)
                {
                    setV0(static_cast<uint32_t>(static_cast<int32_t>(left) - static_cast<int32_t>(right)));
                    return true;
                }
                if (left == 0u)
                    break;
            }
            setV0(0);
            return true;
        case 30: // strncpy
        {
            bool ended = false;
            for (uint32_t i = 0; i < a2; ++i)
            {
                const uint8_t character = ended ? 0u : m_memory.read8(a1 + i);
                if (character == 0u)
                    ended = true;
                m_memory.write8(a0 + i, character);
            }
            setV0(a0);
            return true;
        }
        case 31: // strpbrk
        {
            const std::string accept = m_memory.readString(a1, 4096u);
            for (uint32_t i = 0; i < (1u << 20); ++i)
            {
                const char character = static_cast<char>(m_memory.read8(a0 + i));
                if (character == 0)
                    break;
                if (accept.find(character) != std::string::npos)
                {
                    setV0(a0 + i);
                    return true;
                }
            }
            setV0(0);
            return true;
        }
        case 33: // strspn
        {
            const std::string accept = m_memory.readString(a1, 4096u);
            uint32_t count = 0;
            for (; count < (1u << 20); ++count)
            {
                const char character = static_cast<char>(m_memory.read8(a0 + count));
                if (character == 0 || accept.find(character) == std::string::npos)
                    break;
            }
            setV0(count);
            return true;
        }
        case 34: // strstr
        {
            const std::string needle = m_memory.readString(a1, 4096u);
            if (needle.empty())
            {
                setV0(a0);
                return true;
            }
            const std::string haystack = m_memory.readString(a0, 1u << 20);
            const size_t position = haystack.find(needle);
            setV0(position == std::string::npos
                      ? 0u
                      : a0 + static_cast<uint32_t>(position));
            return true;
        }
        case 35: // strtok state is intentionally not shared across modules yet.
            setV0(0);
            return true;
        case 36:
        case 38: // strtol / strtoul
        {
            const std::string value = m_memory.readString(a0, 4096u);
            char *end = nullptr;
            const int base = static_cast<int>(a2);
            // [gta-recomp] the IOP's long is 32 bits: out-of-range values saturate there, not at the host's 64-bit limits
            uint32_t parsed = 0;
            if (ordinal == 36)
            {
                const long long v = std::strtoll(value.c_str(), &end, base);
                parsed = static_cast<uint32_t>(static_cast<int32_t>(std::clamp<long long>(v, INT32_MIN, INT32_MAX)));
            }
            else
            {
                const unsigned long long v = std::strtoull(value.c_str(), &end, base);
                const char *digits = value.c_str();
                while (std::isspace(static_cast<unsigned char>(*digits)))
                    ++digits;
                const unsigned long long magnitude = *digits == '-' ? 0ull - v : v;
                parsed = magnitude > UINT32_MAX ? UINT32_MAX
                                                : (*digits == '-' ? 0u - static_cast<uint32_t>(magnitude) : static_cast<uint32_t>(magnitude));
            }
            if (a1 != 0u)
            {
                m_memory.write32(a1, a0 + static_cast<uint32_t>(end - value.c_str()));
            }
            setV0(static_cast<uint32_t>(parsed));
            return true;
        }
        case 37: // atob
            setV0(0);
            return true;
        case 40: // _wmemcopy, count is 32-bit words
            for (uint32_t i = 0; i < a2; ++i)
                m_memory.write32(a0 + i * 4u, m_memory.read32(a1 + i * 4u));
            setV0(a0);
            return true;
        case 41:
            for (uint32_t i = 0; i < a2; ++i)
                m_memory.write32(a0 + i * 4u, a1);
            setV0(a0);
            return true;
        case 43:
            setV0(0);
            return true;
        default:
            return false;
        }
    }
}
