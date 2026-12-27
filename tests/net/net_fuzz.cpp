// [sa] Multiplayer against a hostile player who is IN the game (docs/MULTIPLAYER.md "Rules for what comes in"): the seal keeps strangers out, not a
// changed game that knows the code. A host and two guests on a made-up network; the input says which datagrams come, most of them correctly sealed,
// with any bytes in them. Also the texts a player pastes, the meeting point's answers and boxes sealed with the code. The build has the address and
// undefined behaviour checks on. Run by tools/net_fuzz_check.py: with clang's libFuzzer when it is there, else with random inputs (SA_FUZZ_PLAIN).
#include "test_parts.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#define private public // the insider's keys and sockets
#include "net/seal.h"
#define stretch(secret, salt, bytes, rounds) stretch(secret, salt, bytes, 2) // the slow hash is not what is looked at
#include "net/invite.h"
#include "net/session.h"
#include "net/things.h"
#include "net/meet.h"
#undef private
#include "../../src/net/session.cpp"
#include "../../src/net/meet.cpp"

using namespace sa_net;

// ---- the network: a list of datagrams for each address ----
namespace
{
    struct Datagram
    {
        Address from;
        std::vector<uint8_t> data;
    };
    std::map<uint16_t, std::deque<Datagram>> g_net; // by port: everybody is 127.0.0.1
    uint16_t g_nextPort = 20000;
    void deliver(uint16_t to, uint16_t from, std::vector<uint8_t> d)
    {
        if (auto &q = g_net[to]; q.size() < 2000)
            q.push_back({{0x7F000001u, from}, std::move(d)});
    }
}
namespace sa_net
{
    bool Udp::open(std::string &) { return close(), m_socket = g_nextPort++, m_open = true; }
    bool Udp::listen(const Address &at, std::string &why) { return open(why), m_port = static_cast<uint16_t>(m_socket), m_at = at, true; }
    bool Udp::connect(const Address &to, std::string &why) { return open(why), m_peer = to, m_connected = true; }
    bool Udp::anyPort(std::string &why) { return open(why); }
    bool Udp::renew() { return true; }
    void Udp::close()
    {
        if (m_open)
            g_net.erase(static_cast<uint16_t>(m_socket));
        m_open = m_connected = false, m_port = 0, m_socket = -1;
    }
    uint32_t Udp::ownIp() const { return 0x7F000001u; }
    uint16_t Udp::ownPort() const { return static_cast<uint16_t>(m_socket); }
    void Udp::flush(double) {}
    void Udp::send(const Address &to, const std::vector<uint8_t> &d, double)
    {
        must(d.size() <= kMaxBytes, "a datagram that is too long leaves");
        if (m_open)
            deliver(m_connected ? m_peer.port : to.port, static_cast<uint16_t>(m_socket), d);
    }
    int Udp::receive(uint8_t *buf, size_t size, Address &from)
    {
        auto &q = g_net[static_cast<uint16_t>(m_socket)];
        while (!q.empty())
        {
            const Datagram d = std::move(q.front());
            q.pop_front();
            if (m_connected && d.from != m_peer)
                continue;
            from = d.from;
            if (d.data.size() > size)
                return static_cast<int>(size) + 1;
            std::copy(d.data.begin(), d.data.end(), buf);
            return static_cast<int>(d.data.size());
        }
        return -1;
    }
}

namespace
{
    struct Bytes
    {
        const uint8_t *p, *end;
        uint8_t u8() { return p < end ? *p++ : 0; }
        uint32_t u32() { return u8() | u8() << 8 | u8() << 16 | static_cast<uint32_t>(u8()) << 24; }
        std::vector<uint8_t> some(size_t n)
        {
            n = std::min(n, static_cast<size_t>(end - p));
            std::vector<uint8_t> v(p, p + n);
            return p += n, v;
        }
    };
    PlayerState someone(float x)
    {
        PlayerState s;
        s.pos[0] = x, s.flags = PlayerState::InVehicle, s.model = 411, s.weapon = 30, s.health = 100;
        return s;
    }
    // a good message of any type, then some of its bytes are others
    std::vector<uint8_t> hostileMessage(Bytes &in, uint32_t token, uint8_t from)
    {
        Message m;
        const uint8_t kind = in.u8();
        m.type = static_cast<Type>(1 + kind % 13);
        m.token = token, m.nonce = in.u8(), m.newToken = 5, m.playerId = 2, m.maxPlayers = 8, m.seq = in.u8(), m.time = in.u8() * 50u;
        m.state = someone(static_cast<float>(in.u8())), m.state.id = from, m.state.seq = in.u8() + 1u, m.state.time = m.time;
        m.event.from = from, m.event.to = in.u8() & 1 ? kToAll : in.u8() & 7, m.event.id = in.u8(), m.event.count = in.u8() % 17, m.event.whole = 1;
        for (int i = 0; i < m.event.count; ++i)
            m.event.value[i] = kind & 0x80 ? in.u32() : 0x3F000000u;
        if (m.event.count == 0)
            m.event.whole = 0;
        if (kind & 0x20) // in the form of a thrown thing: things::unpackThing
        {
            static constexpr uint8_t kCount[] = {7, 4, 7, 9, 1};
            const int say = in.u8() % 5;
            m.event.count = kCount[say], m.event.whole = say == 3 ? 3 : 1, m.event.value[0] = 1u << 8 | in.u8() % 40;
            for (int i = 1; i < m.event.count; ++i)
                m.event.value[i] = in.u8() & 1 ? in.u32() : 0x3F000000u;
        }
        m.crowd.from = from, m.crowd.time = m.time;
        if (m.type == Type::Crowd)
            for (int k = in.u8() % 30; k > 0; --k)
            {
                CrowdOne e;
                e.id = static_cast<uint16_t>(in.u8() << (k & 7)), e.flags = in.u8() & 7, e.model = e.flags & 1 ? 411 : 105;
                m.crowd.all.push_back(e);
            }
        std::vector<uint8_t> d = encodeMessage(m);
        for (int k = in.u8() % 12; k > 0; --k)
            d[kHeaderBytes + (in.u8() | in.u8() << 8) % (d.size() - kHeaderBytes)] = in.u8();
        if (kind & 0x40)
            d.resize(in.u8() * 5u + kHeaderBytes);
        return d;
    }
    void lookAt(Session &s, double now)
    {
        for (int p = -1; p <= kMaxPlayers; ++p)
        {
            PlayerState x;
            if (s.remote(p, now, x))
            {
                for (float v : x.pos)
                    must(std::fabs(v) < 20200.0f, "a position far outside");
                must(std::isfinite(x.heading) && (x.flags & ~PlayerState::AllFlags) == 0 && x.weapon <= kLastWeapon && x.skin < kFirstVehicle, "a State's field outside its range");
                if (x.flags & PlayerState::InVehicle)
                    must(x.model >= kFirstVehicle && x.model <= kLastVehicle && x.seat <= 8 && x.ride < (x.seat ? kMaxPlayers : 256), "a vehicle outside its range");
            }
            must(s.name(p).size() < kNameBytes, "a name that is too long");
            (void)s.answerMs(p), (void)s.quietMs(p), (void)s.visitor(p), (void)s.shownLateMs(p);
        }
        size_t events = 0;
        for (ModEvent e; s.takeEvent(e); ++events)
        {
            must(validEvent(e) && e.from != s.id(), "an event that is not valid, or one of its own");
            things::Thing t;
            for (int say = 0; say < 5; ++say)
                if (things::unpackThing(static_cast<things::Say>(say), e, t))
                    for (int k = 0; k < 3; ++k)
                        must(std::fabs(t.at[k]) <= kMaxXY && std::fabs(t.speed[k]) <= things::kMostSpeed && std::isfinite(t.turn[k]), "a thing outside its range");
        }
        must(events < 1000, "events without an end");
        size_t parts = 0;
        for (CrowdPart c; s.takeCrowd(c); ++parts)
            must(c.from < kMaxPlayers && c.all.size() <= kCrowdMax, "a crowd outside its range");
        must(parts <= 200, "crowds without an end");
    }

    void hostileSession(Bytes &in)
    {
        g_net.clear(), g_nextPort = 20000;
        double now = 100000;
        std::string why;
        Session h(1), a(1), b(1), *const all[] = {&h, &a, &b};
        Key k{};
        h.setSecret(k), k[0] = 1, a.setSecret(k), k[0] = 2, b.setSecret(k);
        h.host({0x7F000001u, 0}, 8, "ABCD2345", why);
        const Address at{0x7F000001u, h.port()};
        a.join(at, "ABCD2345", why), b.join(at, "ABCD2345", why);
        const PlayerState here = someone(5);
        const auto run = [&](int frames, double ms) {
            for (int f = 0; f < frames; ++f, now += ms)
                for (Session *s : all)
                    s->poll(now, &here);
        };
        run(6, 16);
        must(a.phase() == Phase::Joined && b.phase() == Phase::Joined, "two guests come in");
        while (in.p < in.end)
        {
            const uint8_t op = in.u8();
            Session &g = op & 16 ? b : a;
            const int seat = g.id();
            switch (op % 10)
            {
            case 0: case 1: case 2: // a hostile guest to the host
                if (g.phase() == Phase::Joined)
                    deliver(at.port, g.m_udp.ownPort(), seal::sealUp(g.m_line.out, ++g.m_line.sent, hostileMessage(in, g.m_token, static_cast<uint8_t>(seat)), kHeaderBytes));
                break;
            case 3: case 4: case 5: // a hostile host to a guest
                if (g.phase() == Phase::Joined && seat > 0 && h.m_guests[seat].here)
                    deliver(g.m_udp.ownPort(), at.port, seal::sealUp(h.m_guests[seat].line.out, ++h.m_guests[seat].line.sent, hostileMessage(in, g.m_token, in.u8() & 7), kHeaderBytes));
                break;
            case 6: // not sealed: a stranger, or somebody with a player's address
                deliver(op & 32 ? at.port : g.m_udp.ownPort(), op & 64 ? 30000 : op & 32 ? g.m_udp.ownPort() : at.port, op & 128 ? in.some(in.u8()) : hostileMessage(in, g.m_token, 0));
                break;
            case 7: run(1 + in.u8() % 4, 1 + in.u8() * (op & 128 ? 60 : 1)); break;
            case 8:
                for (Session *s : all)
                    lookAt(*s, now);
                break;
            case 9:
                switch (in.u8() % 7)
                {
                case 0: h.kick(in.u8() % 9, in.u8() & 1); break;
                case 1: h.setGuard(in.u8() & 1, in.u8() & 1); break;
                case 2: h.changeCode(in.u8() & 1 ? "ABCD2345" : "WXYZ6789"); break;
                case 3: g.leave(), g.join(at, "ABCD2345", why); break;
                case 4:
                    for (const auto &v : h.asking())
                        h.decide(v.who, in.u8() & 1);
                    break;
                case 5: h.sendEvent([&] { ModEvent e; e.id = in.u8(); return e; }()); break;
                case 6: g.leave(), g.joinOpen("ABCD2345", why), g.addWay(at); break;
                }
                break;
            }
        }
        run(3, 16);
        for (Session *s : all)
            lookAt(*s, now);
    }
    void pastedTexts(Bytes &in)
    {
        const uint8_t what = in.u8();
        const std::vector<uint8_t> raw = in.some(4000);
        const std::string t(raw.begin(), raw.end());
        Invite i;
        if (parseInvite(t, i))
        {
            must(!i.at.empty() && i.at.size() <= kInviteAddresses && i.code == cleanCode(i.code) && i.version.size() <= 16, "an invite outside its limits");
            for (char c : i.version)
                must(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == ':' || c == '-', "a version with other letters");
        }
        Address a;
        (void)parseAddress(t, what & 1, a);
        must(playerNameFrom(playerNameFrom(t)) == playerNameFrom(t) && playerNameFrom(t).size() < kNameBytes, "a name");
        (void)codeText(cleanCode(t));
        MeetAnswer m;
        if (readAnswer(t, what & 2 ? kWaysDigits : kCardDigits, m))
            must(m.again >= 3 && m.again <= 60 && m.boxes.size() <= 9, "an answer outside its limits");
        // a box of somebody with the code: any bytes in it, correctly sealed
        Key k{};
        MeetWays w;
        MeetCard c;
        uint64_t session = 0;
        std::vector<uint8_t> plain = raw;
        plain.resize(kWaysBytes), plain[0] = 1;
        if (openWays(k, sealBox(k, plain, kWaysBytes), w))
            must(w.at.size() <= kMostWays, "too many ways");
        plain.resize(kCardBytes);
        if (openCard(k, sealBox(k, plain, kCardBytes), c, session))
            must(c.players <= kMaxPlayers && c.maxPlayers <= kMaxPlayers && c.name.size() < kNameBytes, "a card outside its limits");
        must(c.version.size() <= kCardVersionBytes && c.game.empty() == c.version.empty() && (c.game.empty() || versionNumber(c.version, c.game) == c.gameVersion), "a card that names a game it does not prove");
        (void)openWays(k, t, w), (void)openCard(k, t, c, session), (void)openWays(k, t.substr(0, kWaysDigits), w);
        std::array<uint8_t, 12> id{};
        std::vector<uint8_t> stun = raw;
        (void)stunAnswer(stun, id, a);
        if (stun.size() >= 20)
        {
            stun[0] = stun[1] = 1, stun[2] = static_cast<uint8_t>((stun.size() - 20) >> 8), stun[3] = static_cast<uint8_t>(stun.size() - 20);
            std::fill(stun.begin() + 8, stun.begin() + 20, uint8_t{0});
            (void)stunAnswer(stun, id, a);
        }
        (void)punchIsReal(k, raw);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n)
{
    Bytes in{p, p + n};
    in.u8() % 4 ? hostileSession(in) : pastedTexts(in);
    return 0;
}

#ifdef SA_FUZZ_PLAIN
int main(int argc, char **argv) // SECONDS [SEED]
{
    const double seconds = argc > 1 ? std::atof(argv[1]) : 10.0;
    const unsigned seed = argc > 2 ? static_cast<unsigned>(std::atoi(argv[2])) : 1u;
    std::mt19937 rnd(seed);
    const auto begin = std::chrono::steady_clock::now();
    unsigned long long runs = 0;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() < seconds)
    {
        std::vector<uint8_t> in(rnd() % 1500);
        for (uint8_t &b : in)
            b = static_cast<uint8_t>(rnd() >> 8);
        LLVMFuzzerTestOneInput(in.data(), in.size());
        ++runs;
    }
    std::printf("%llu inputs, seed %u: nothing broken\n", runs, seed);
    return 0;
}
#endif
