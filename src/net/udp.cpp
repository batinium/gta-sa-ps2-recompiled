// [sa] See udp.h.
#include "net/udp.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "util/bytes.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace sa_net
{
    namespace
    {
#if defined(_WIN32)
        using Handle = SOCKET;
        using Length = int;
        void closeHandle(Handle s) { ::closesocket(s); }
        std::string socketError() { return "error " + std::to_string(WSAGetLastError()); }
        bool tooLong() { return WSAGetLastError() == WSAEMSGSIZE; }
        // "nobody listens there" of an earlier send: not this datagram's fault, the next may be fine
        bool portUnreachable() { return WSAGetLastError() == WSAECONNRESET; }
        Trouble trouble()
        {
            switch (WSAGetLastError())
            {
            case WSAECONNRESET:
            case WSAECONNREFUSED: return Trouble::Closed;
            case WSAEACCES: return Trouble::NotAllowed;
            case WSAEHOSTUNREACH: return Trouble::NoWay;
            case WSAEHOSTDOWN: return Trouble::HostDown;
            case WSAENETUNREACH:
            case WSAENETDOWN:
            case WSAEADDRNOTAVAIL: return Trouble::NoNetwork;
            default: return Trouble::None;
            }
        }
#else
        using Handle = int;
        using Length = socklen_t;
        void closeHandle(Handle s) { ::close(s); }
        std::string socketError() { return std::strerror(errno); }
        bool tooLong() { return false; } // recvfrom cuts it and gives the buffer's length
        bool portUnreachable() { return errno == ECONNREFUSED || errno == EINTR; }
        Trouble trouble()
        {
            switch (errno)
            {
            case ECONNREFUSED: return Trouble::Closed;
            case EPERM:
            case EACCES: return Trouble::NotAllowed;
            case EHOSTUNREACH: return Trouble::NoWay;
            case EHOSTDOWN: return Trouble::HostDown;
            case ENETUNREACH:
            case ENETDOWN:
            case EADDRNOTAVAIL: return Trouble::NoNetwork;
            default: return Trouble::None;
            }
        }
#endif
        sockaddr_in toSystem(const Address &a)
        {
            sockaddr_in s{};
            s.sin_family = AF_INET;
            s.sin_port = htons(a.port);
            s.sin_addr.s_addr = htonl(a.ip);
            return s;
        }
    }

    bool parseAddress(const std::string &text, bool portOnly, Address &out)
    {
        const size_t colon = text.rfind(':');
        const std::string port = colon == std::string::npos ? text : text.substr(colon + 1);
        std::string ip = colon == std::string::npos ? std::string() : text.substr(0, colon);
        if ((ip.empty() && (!portOnly || colon != std::string::npos)) || port.empty() || port.size() > 5 ||
            port.find_first_not_of("0123456789") != std::string::npos)
            return false;
        const int p = std::atoi(port.c_str());
        if (p < 1 || p > 65535)
            return false;
        Address a;
        a.port = static_cast<uint16_t>(p);
        if (ip == "localhost")
            ip = "127.0.0.1";
        if (!ip.empty())
        {
            unsigned b[4];
            char rest;
            if (ip.size() > 15 || ip.find_first_not_of("0123456789.") != std::string::npos ||
                std::sscanf(ip.c_str(), "%3u.%3u.%3u.%3u%c", &b[0], &b[1], &b[2], &b[3], &rest) != 4 || b[0] > 255 || b[1] > 255 || b[2] > 255 ||
                b[3] > 255)
                return false;
            a.ip = (b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3];
            if (a.ip == 0 && !portOnly)
                return false;
        }
        out = a;
        return true;
    }

    std::string addressText(const Address &a)
    {
        char b[32];
        std::snprintf(b, sizeof b, "%u.%u.%u.%u:%u", a.ip >> 24, a.ip >> 16 & 255u, a.ip >> 8 & 255u, a.ip & 255u, static_cast<unsigned>(a.port));
        return b;
    }

    std::vector<uint32_t> lookUpHost(const std::string &name)
    {
        std::vector<uint32_t> all;
#if defined(_WIN32)
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            return all;
#endif
        addrinfo want{}, *first = nullptr;
        want.ai_family = AF_INET, want.ai_socktype = SOCK_DGRAM;
        if (::getaddrinfo(name.c_str(), nullptr, &want, &first) == 0)
            for (const addrinfo *a = first; a && all.size() < 4; a = a->ai_next)
                if (a->ai_family == AF_INET)
                    all.push_back(ntohl(reinterpret_cast<const sockaddr_in *>(a->ai_addr)->sin_addr.s_addr));
        if (first)
            ::freeaddrinfo(first);
#if defined(_WIN32)
        WSACleanup();
#endif
        return all;
    }

    uint32_t localAddress()
    {
        // connecting a UDP socket only picks the way out; the first is an address reserved for documentation, for computers
        // that reach the internet, the others are the usual home networks without one
        for (const uint32_t to : {0xCB007101u, 0xC0A80101u, 0x0A000001u, 0xAC100001u})
        {
            Udp probe;
            std::string why;
            if (!probe.connect({to, 9}, why))
                continue;
            if (const uint32_t ip = probe.ownIp(); ip && (ip >> 24) != 127)
                return ip;
        }
        return 0;
    }

    bool usableNetwork(const std::string &name, uint32_t ip, uint32_t mask, bool tunnel, Network &out)
    {
        const auto in = [ip](uint32_t net, int bits) { return (ip ^ net) >> (32 - bits) == 0; };
        if (!ip || in(0x7F000000u, 8) || in(0xA9FE0000u, 16) || in(0xC0000000u, 29)) // itself, made up, a mobile connection's IPv4 over IPv6
            return false;
        for (const char *closed : {"rmnet", "ccmni", "pdp_ip", "wwan", "clat",                                  // mobile: Android, iOS, Linux
                                   "vEthernet (WSL", "vEthernet (Default Switch", "VirtualBox", "VMware", // networks for virtual machines
                                   "vboxnet", "vmnet", "virbr", "docker", "br-", "veth"})
            if (name.find(closed) != std::string::npos)
                return false;
        out = {ip, mask, tunnel || in(0x64400000u, 10) || mask == 0xFFFFFFFFu || name.rfind("zt", 0) == 0 || name.rfind("feth", 0) == 0 || name.find("ZeroTier") != std::string::npos}; // Tailscale's range; ZeroTier's names
        return true;
    }

    std::vector<uint32_t> neighbours(const Network &n)
    {
        std::vector<uint32_t> all;
        const uint32_t mask = n.mask | 0xFFFFFF00u, first = n.ip & mask;
        for (uint32_t ip = first + 1; ip < (first | ~mask); ++ip)
            if (ip != n.ip)
                all.push_back(ip);
        return all;
    }

    std::vector<Network> ownNetworks()
    {
        std::vector<Network> all;
        const auto add = [&all](const std::string &name, uint32_t ip, uint32_t mask, bool tunnel) {
            Network n;
            if (all.size() < 16 && usableNetwork(name, ip, mask, tunnel, n) && std::none_of(all.begin(), all.end(), [&](const Network &o) { return o.ip == n.ip; }))
                all.push_back(n);
        };
#if defined(_WIN32)
        std::vector<uint8_t> room;
        ULONG size = 16384, result = ERROR_BUFFER_OVERFLOW;
        for (int tries = 0; tries < 4 && result == ERROR_BUFFER_OVERFLOW; ++tries)
        {
            room.resize(size);
            result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                          reinterpret_cast<IP_ADAPTER_ADDRESSES *>(room.data()), &size);
        }
        if (result == NO_ERROR)
            for (const IP_ADAPTER_ADDRESSES *a = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(room.data()); a; a = a->Next)
            {
                if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_WWANPP || a->IfType == IF_TYPE_WWANPP2)
                    continue;
                std::string name; // the one Windows shows and the driver's: only their English letters matter here
                for (const wchar_t *text : {a->FriendlyName, a->Description})
                    for (name += '|'; text && *text; ++text)
                        name += *text < 128 ? static_cast<char>(*text) : '?';
                for (const IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next)
                {
                    const ULONG bits = std::min<ULONG>(32, u->OnLinkPrefixLength);
                    add(name, ntohl(reinterpret_cast<const sockaddr_in *>(u->Address.lpSockaddr)->sin_addr.s_addr), bits ? 0xFFFFFFFFu << (32 - bits) : 0u,
                        a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL);
                }
            }
#else
        ifaddrs *first = nullptr;
        if (::getifaddrs(&first) == 0)
        {
            for (const ifaddrs *a = first; a; a = a->ifa_next)
                if (a->ifa_addr && a->ifa_netmask && a->ifa_addr->sa_family == AF_INET && a->ifa_flags & IFF_UP)
                    add(a->ifa_name, ntohl(reinterpret_cast<const sockaddr_in *>(a->ifa_addr)->sin_addr.s_addr),
                        ntohl(reinterpret_cast<const sockaddr_in *>(a->ifa_netmask)->sin_addr.s_addr), a->ifa_flags & IFF_POINTOPOINT);
            ::freeifaddrs(first);
        }
#endif
        const uint32_t out = localAddress();
        std::stable_sort(all.begin(), all.end(), [out](const Network &a, const Network &b) { return (a.vpn ? 2 : a.ip != out) < (b.vpn ? 2 : b.ip != out); });
        return all;
    }

    uint32_t Udp::ownIp() const
    {
        sockaddr_in a{};
        Length n = sizeof a;
        if (!m_open || ::getsockname(static_cast<Handle>(m_socket), reinterpret_cast<sockaddr *>(&a), &n) != 0)
            return 0;
        return ntohl(a.sin_addr.s_addr);
    }

    uint16_t Udp::ownPort() const
    {
        sockaddr_in a{};
        Length n = sizeof a;
        return m_open && ::getsockname(static_cast<Handle>(m_socket), reinterpret_cast<sockaddr *>(&a), &n) == 0 ? ntohs(a.sin_port) : uint16_t{0};
    }

    bool Udp::allowBroadcast()
    {
        const int on = 1;
        return m_open && ::setsockopt(static_cast<Handle>(m_socket), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&on), sizeof on) == 0;
    }

    bool Udp::open(std::string &why)
    {
        close();
#if defined(_WIN32)
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            return why = "no network", false;
        const Handle s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET)
        {
            why = socketError();
            WSACleanup();
            return false;
        }
        u_long on = 1;
        ::ioctlsocket(s, FIONBIO, &on);
#else
        const Handle s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s < 0)
            return why = socketError(), false;
        ::fcntl(s, F_SETFL, ::fcntl(s, F_GETFL, 0) | O_NONBLOCK);
        ::fcntl(s, F_SETFD, FD_CLOEXEC); // "Restart now" starts a new process: the port must not go with it
#endif
        // A host of eight gets some 300 kB a second and sends more: Windows keeps 64 kB, gone in a fifth of a second of loading. Refused: as it was.
        for (const int which : {SO_RCVBUF, SO_SNDBUF})
        {
            const int bytes = 512 * 1024;
            int has = 0;
            Length n = sizeof has;
            if (::getsockopt(s, SOL_SOCKET, which, reinterpret_cast<char *>(&has), &n) != 0 || has < bytes) // a Mac has more from the start
                (void)::setsockopt(s, SOL_SOCKET, which, reinterpret_cast<const char *>(&bytes), sizeof bytes);
        }
        m_socket = static_cast<intptr_t>(s);
        m_open = true, m_trouble = Trouble::None;
        return true;
    }

    bool Udp::listen(const Address &at, std::string &why)
    {
        if (!open(why))
            return false;
        sockaddr_in a = toSystem(at);
        Length n = sizeof a;
        if (::bind(static_cast<Handle>(m_socket), reinterpret_cast<sockaddr *>(&a), n) != 0 ||
            ::getsockname(static_cast<Handle>(m_socket), reinterpret_cast<sockaddr *>(&a), &n) != 0)
        {
            why = socketError();
            close();
            return false;
        }
        m_port = ntohs(a.sin_port);
        m_at = {at.ip, m_port};
        return true;
    }

    bool Udp::anyPort(std::string &why) { return open(why); }

    bool Udp::renew()
    {
        std::string why;
        return m_at.port && listen(Address(m_at), why);
    }

    bool Udp::connect(const Address &to, std::string &why)
    {
        if (!open(why))
            return false;
        const sockaddr_in a = toSystem(to);
        if (::connect(static_cast<Handle>(m_socket), reinterpret_cast<const sockaddr *>(&a), sizeof a) != 0)
        {
            why = socketError();
            const Trouble t = trouble();
            close();
            m_trouble = t;
            return false;
        }
        m_peer = to;
        m_connected = true;
        return true;
    }

    void Udp::close()
    {
        if (!m_open)
            return;
        closeHandle(static_cast<Handle>(m_socket));
#if defined(_WIN32)
        WSACleanup();
#endif
        m_socket = -1;
        m_open = m_connected = false;
        m_port = 0;
        m_held.clear();
    }

    void Udp::sendNow(const Address &to, const std::vector<uint8_t> &data)
    {
        // a full buffer or an unreachable host drops the datagram: the protocol lives with lost ones
        const auto *p = reinterpret_cast<const char *>(data.data());
        bool sent;
        if (m_gate.port)
        {
            std::vector<uint8_t> d;
            sa_util::putLe32(d, to.ip), sa_util::putLe16(d, to.port);
            d.insert(d.end(), data.begin(), data.end());
            const sockaddr_in a = toSystem(m_gate);
            sent = ::sendto(static_cast<Handle>(m_socket), reinterpret_cast<const char *>(d.data()), static_cast<int>(d.size()), 0, reinterpret_cast<const sockaddr *>(&a), sizeof a) >= 0;
        }
        else if (m_connected)
            sent = ::send(static_cast<Handle>(m_socket), p, static_cast<int>(data.size()), 0) >= 0;
        else
        {
            const sockaddr_in a = toSystem(to);
            sent = ::sendto(static_cast<Handle>(m_socket), p, static_cast<int>(data.size()), 0, reinterpret_cast<const sockaddr *>(&a), sizeof a) >= 0;
        }
        if (!sent)
            if (const Trouble t = trouble(); t != Trouble::None)
                m_trouble = t;
    }

    void Udp::send(const Address &to, const std::vector<uint8_t> &data, double nowMs)
    {
        if (!m_open)
            return;
        if (m_loss > 0 && static_cast<int>(m_rand() % 100u) < m_loss)
            return;
        if (m_delay <= 0 && m_jitter <= 0)
            return sendNow(to, data);
        if (m_held.size() < 4096)
            m_held.push_back({nowMs + m_delay + (m_jitter > 0 ? static_cast<double>(m_rand() % static_cast<unsigned>(m_jitter + 1)) : 0.0), to, data});
    }

    void Udp::flush(double nowMs)
    {
        size_t kept = 0;
        for (size_t i = 0; i < m_held.size(); ++i)
        {
            if (m_held[i].at <= nowMs)
                sendNow(m_held[i].to, m_held[i].data);
            else
            {
                if (kept != i)
                    m_held[kept] = std::move(m_held[i]);
                ++kept;
            }
        }
        m_held.resize(kept);
    }

    int Udp::receive(uint8_t *buf, size_t size, Address &from)
    {
        if (!m_open)
            return -1;
        // one byte more than asked: a datagram that does not fit is told apart from one that just does
        uint8_t big[2048];
        const size_t room = size + 1 < sizeof big ? size + 1 : sizeof big;
        for (int tries = 0; tries < 16; ++tries)
        {
            sockaddr_in a{};
            Length n = sizeof a;
            const auto got = ::recvfrom(static_cast<Handle>(m_socket), reinterpret_cast<char *>(big), static_cast<int>(room), 0,
                                        reinterpret_cast<sockaddr *>(&a), &n);
            if (got < 0)
            {
                if (const Trouble t = trouble(); t != Trouble::None)
                    m_trouble = t;
                if (portUnreachable())
                    continue;
                if (!tooLong())
                    return -1;
            }
            from = m_connected ? m_peer : Address{ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)};
            const int front = m_gate.port ? 6 : 0;
            if (got < front || static_cast<size_t>(got) > size)
                return static_cast<int>(size) + 1;
            if (front)
                from = {sa_util::le32(big), sa_util::le16(big + 4)};
            for (int i = front; i < static_cast<int>(got); ++i)
                buf[i - front] = big[i];
            return static_cast<int>(got) - front;
        }
        return -1;
    }

}
