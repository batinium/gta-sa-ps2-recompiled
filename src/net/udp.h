// [sa] One non-blocking IPv4 UDP socket for the multiplayer session (docs/MULTIPLAYER.md), the same on every platform. No thread:
// the session asks for what has arrived. For tests it can lose and delay what it sends.
#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace sa_net
{
    struct Address
    {
        uint32_t ip = 0; // host byte order; 0: every network of this computer (only to listen on)
        uint16_t port = 0;
        bool operator==(const Address &o) const { return ip == o.ip && port == o.port; }
        bool operator!=(const Address &o) const { return !(*this == o); }
    };
    // "192.168.1.20:7777" (or "localhost:7777"); with `portOnly` also "7777" (ip 0). Numbers only: a name would need a lookup, which
    // can stop the game for seconds. False: not an address, or port 0.
    bool parseAddress(const std::string &text, bool portOnly, Address &out);

    std::string addressText(const Address &a); // "192.168.1.20:7777"
    // This computer's own address on its way to the internet, 0 when there is none. Asks the system which way it would send; nothing is sent.
    uint32_t localAddress();
    // One of the networks this computer is in: Wi-Fi, a cable, its own hotspot, a VPN such as Tailscale.
    struct Network
    {
        uint32_t ip = 0, mask = 0; // host byte order
        bool vpn = false;          // a tunnel: a question to everybody in it goes nowhere
        uint32_t everybody() const { return ip | ~mask; } // the address that reaches all of it
    };
    // The other addresses of a home network, one by one: all of a small one, of a large one the 254 around our own.
    std::vector<uint32_t> neighbours(const Network &n);
    // All of them where somebody else could reach this computer, the one localAddress() gives first, VPNs last. Not: this computer itself, a mobile
    // connection (nobody gets in there), a network for virtual machines, an address the system made up because no router answered.
    std::vector<Network> ownNetworks();
    // sorts out one address for ownNetworks(); `name`: the interface's. False: not one to show
    bool usableNetwork(const std::string &name, uint32_t ip, uint32_t mask, bool tunnel, Network &out);

    inline bool inNet(uint32_t ip, uint32_t net, int bits) { return (ip ^ net) >> (32 - bits) == 0; }
    inline bool vpnRange(uint32_t ip) { return inNet(ip, 0x64400000u, 10); } // Tailscale's; providers use it too, for customers without an address of their own
    inline bool privateRange(uint32_t ip) { return inNet(ip, 0x0A000000u, 8) || inNet(ip, 0xAC100000u, 12) || inNet(ip, 0xC0A80000u, 16); }
    // the IPv4 addresses of a host name, up to four. BLOCKS for seconds: only from a worker thread.
    std::vector<uint32_t> lookUpHost(const std::string &name);

    // What the system said about a datagram that did not go out, or came back; what it means for a player: net/reach.h
    enum class Trouble : uint8_t
    {
        None,
        Closed,     // the other device answers that nothing listens at that port
        NotAllowed, // this program may not send: a firewall or a security app here, a permission of the system
        NoWay,      // "no route to host"
        HostDown,   // no device has that address
        NoNetwork,  // no network to send into
    };

    constexpr uint32_t kStunCookie = 0x2112A442u; // bytes 4 to 7 of every STUN message (RFC 8489), big endian

    class Udp
    {
    public:
        Udp() = default;
        ~Udp() { close(); }
        Udp(const Udp &) = delete;
        Udp &operator=(const Udp &) = delete;

        bool listen(const Address &at, std::string &why); // the host: anyone may send to it
        bool connect(const Address &to, std::string &why); // a guest: the system drops what does not come from `to`
        bool anyPort(std::string &why); // to ask many: the system gives it a port with the first datagram. Not listening, so no firewall has a question about it
        bool allowBroadcast(); // an open socket may send to a whole network
        bool renew(); // a listening socket, made again on the same port: a phone may take it away while another app is in front
        void close();
        bool isOpen() const { return m_open; }
        uint32_t ownIp() const; // the address this socket sends from; 0: not decided
        uint16_t port() const { return m_port; } // the port listen() got (0 asked for: the system's choice)
        uint16_t ownPort() const; // the same for any socket; 0: it has none before its first datagram

        void send(const Address &to, const std::vector<uint8_t> &data, double nowMs);
        // the next datagram that has arrived; its length (one longer than `size` comes as size + 1: the caller drops it), -1: none
        int receive(uint8_t *buf, size_t size, Address &from);
        Trouble takeTrouble() { const Trouble t = m_trouble; return m_trouble = Trouble::None, t; } // the last one since it was asked
        void flush(double nowMs); // sends what a test's delay held back

        // tests: every datagram sent is lost with `lossPercent`, the others leave delayMs + 0..jitterMs later
        void setTestLink(int delayMs, int jitterMs, int lossPercent) { m_delay = delayMs, m_jitter = jitterMs, m_loss = lossPercent; }

        // tests: everything goes through a stand-in for a router at this address, which gets and gives datagrams with the other side's address
        // (u32 ip, u16 port) in front of them
        void setTestGate(const Address &gate) { m_gate = gate; }

    private:
        bool open(std::string &why);
        void sendNow(const Address &to, const std::vector<uint8_t> &data);

        struct Held
        {
            double at;
            Address to;
            std::vector<uint8_t> data;
        };
        intptr_t m_socket = -1;
        bool m_open = false, m_connected = false;
        Trouble m_trouble = Trouble::None;
        Address m_peer;
        uint16_t m_port = 0;
        Address m_at; // what listen() was asked for
        Address m_gate;
        int m_delay = 0, m_jitter = 0, m_loss = 0;
        std::vector<Held> m_held;
        std::minstd_rand m_rand{12345};
    };
}
