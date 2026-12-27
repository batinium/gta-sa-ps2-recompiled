// [sa] The multiplayer protocol (docs/MULTIPLAYER.md): THE one place that says what is on the wire. Header-only standard C++, no
// sockets, no game: tests/net/net_test.cpp includes it alone.
//
// UDP, one datagram = one message. All numbers are little endian, floats are IEEE 754 single, sizes are fixed: a datagram whose
// length is not exactly the length of its type is dropped. Every field is checked in decodeMessage(); a message is used whole or not at all.
//
//   header (12 bytes)   u32 magic "SAnt" | u16 kProtocol | u8 type | u8 0 | u32 token (0 until the host gave one)
//
//   type          from    bytes after the header
//   1 Hello       guest   u32 nonce, u32 gameVersion, u64 cookie (0 in the first one), proof[16], who[32] (the player's key and name, encrypted), zeros up to kHelloBytes
//   2 Challenge   host    u32 nonce, u64 cookie, salt[16], u64 hostId (encrypted)
//   3 Welcome     host    u32 nonce, u32 token, u8 playerId, u8 maxPlayers, u16 0, u64 hostNonce, proof[16]
//   4 Refuse      host    u32 nonce, u8 reason, 3 x u8 0
//   5 Ping        both    u32 time (ms, the sender's clock), u8 players (host: bit n = player n is here), 3 x u8 0, 8 x name[16]
//                         (the host sends everybody's, a guest only its own, in its own place), Clock (the host's), u8 rules (the host's, Rules), u8 choices (the host's, Choices), u8 0
//   6 Pong        both    u32 time (copied from the Ping), 4 x u8 0
//   7 State       both    PlayerState, see encodeState(); the host passes every guest's on to the other guests
//   8 Leave       both    u8 reason, 3 x u8 0
//   9 Look        anyone  u32 nonce, zeros up to kHelloBytes: "is there a game?", sent to the whole home network while the page is open
//  10 Here        host    u32 nonce, u32 gameVersion, u8 players (how many), u8 maxPlayers, u8 1 when it asks for a code, u8 0, name[16] (the host's)
//  11 Event       both    ModEvent: numbers from one mod to the same mod on the other side, see encodeEvent()
//  12 EventAck    both    u32 the Event number this side waits for next, 4 x u8 0
//  13 Crowd       both    cars and people around a player, see encodeCrowd(); the one message whose length varies
//
// A name is 16 bytes: letters A-Z a-z, digits, space and . _ - ; the rest zeros. Anything else and the datagram is dropped.
//
// Events are the one thing that always arrives, and in order: every link (host and one guest) numbers them, and they are sent again
// until the EventAck came. They carry numbers only. The id is a checksum of the mod's and the event's name, made on each side; the
// receiver acts only on ids its own mods asked for.
//
// Joining: Hello -> Challenge -> Hello with the cookie -> Welcome. The host keeps nothing about an address before the cookie came
// back, so a forged sender address costs it one small answer (smaller than the Hello). From the Welcome on, every datagram in both
// directions carries the guest's token and must come from the same address.
//
// Secrets (seal.h): both sides make the game's key from the join code and the salt. The second Hello and the Welcome prove that the sender
// has it. From then on everything (types 5 to 8 and 11 to 13) is encrypted with a key of its own for each guest and direction:
//   header | u64 counter | the encrypted bytes after the header | tag[16]
// A changed, forged or repeated datagram is dropped. Without a code the key is made from an empty one: still encrypted, but anyone can join.
//
// Who is it: the host knows a player again by a key, not by the name, which anybody can type (blocking, "ask me first"). Every install has a
// secret of its own; the key is made from it and the host's id, so two hosts cannot compare their guests, and only the host can read it.
//
// Changing anything here: raise kProtocol. Two different protocol numbers never play together.
#pragma once

#include "net/seal.h"
#include "util/bytes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sa_net
{
    constexpr uint32_t kMagic = 0x746E4153u; // "SAnt"
    constexpr uint16_t kProtocol = 9;
    constexpr int kMaxPlayers = 8;   // player 0 is the host. A Ping has one bit for each in a byte; more need a wider mask
    constexpr int kUsualPlayers = 4; // when the host has not chosen: each one more costs the host's line and everybody's device (docs/MULTIPLAYER.md)
    constexpr size_t kHeaderBytes = 12, kHelloBytes = 80, kOldHelloBytes = 64, kStateBytes = kHeaderBytes + 68;
    constexpr size_t kNameBytes = 16;
    constexpr int kMaxEventValues = 16;
    constexpr uint32_t kEventVote = 255; // a vote to kick (net/vote.h): the session's own, the game never sees it
    constexpr uint32_t kAnyOrderBelow = 256; // events with a lower number are the game's own: they do not wait for a lost one before them
    constexpr uint8_t kToAll = 255;
    constexpr uint16_t kDefaultPort = 7777; // the host takes the first free one of kPorts from here; a Look asks all of them
    constexpr int kPorts = 4;
    constexpr size_t kMaxBytes = 1200; // the receive buffer: more than any message, far below any network's packet limit

    enum class Type : uint8_t { Hello = 1, Challenge, Welcome, Refuse, Ping, Pong, State, Leave, Look, Here, Event, EventAck, Crowd };
    inline bool sealed(Type t) { return (t >= Type::Ping && t <= Type::Leave) || (t >= Type::Event && t <= Type::Crowd); }
    enum class Reason : uint8_t { None = 0, Full, OtherProtocol, OtherGame, Bye, Timeout, WrongCode, Kicked, Blocked, Locked, Declined, Asking, VotedOut, CodeOver, Count }; // Asking: not a no, the host is being asked; CodeOver: only to who proves that it has a code of this game from before

    // what a player does; all of it is the sender's own business: nobody else simulates this player
    struct PlayerState
    {
        enum : uint16_t { Dead = 1, InAir = 2, InVehicle = 4, Aiming = 8, Firing = 16, Crouched = 32, Paused = 64, Through = 128, Watching = 256, NoStreets = 512, AllFlags = 1023 }; // Paused: their game stands still;
        // Through: nothing between this player and the others touches or hurts (they have finished a race), and the others do not see them;
        // NoStreets: this game makes no traffic and no people now (a race); Watching, only with Through: they are not there, `pos` is what they look at
        uint8_t id = 0;         // which player
        uint32_t seq = 0;       // +1 per State of this player; an older one than the last is dropped
        uint32_t time = 0;      // ms on the sender's clock: only differences mean something
        uint16_t flags = 0;
        uint8_t area = 0;       // the interior (0: outside); two players see each other only in the same one
        uint8_t weapon = 0;     // the game's weapon type, 0..46 (0: fist)
        uint8_t health = 0, armour = 0, fullHealth = 0; // fullHealth: what `health` is when nothing is missing, 0: not known
        uint16_t skin = 0;      // who the player plays: a person's model of the disc (0: CJ)
        float pos[3] = {};      // metres
        float vel[3] = {};      // metres per second
        float heading = 0;      // radians, -pi..pi, 0 = north
        // the vehicle (zeros unless InVehicle); pos / vel are the vehicle's then
        uint16_t model = 0;     // 400..611, the disc's ids
        uint16_t carHealth = 0; // 0..1000 and a little more
        uint8_t colour[2] = {};
        uint8_t seat = 0;       // 0 = driver, 1..8: a passenger in the car of player `ride`; pos, model ... are that car's then
        uint8_t ride = 0;       // meaningful with seat > 0 only
        uint8_t radio = 0;      // a driver's: the station, 1 to 11, kRadioOff; 0: nothing to share
        uint8_t taken = 0;      // a driver's: bit n = the game's own people sit in passenger seat n + 1
        float aim[2] = {};      // where it points a weapon: radians, 0 = north, and up
        float quat[4] = {0, 0, 0, 1}; // x, y, z, w; length 1
    };

    // a message from a mod to the same mod on other computers: `count` numbers, value i is a whole number when bit i of `whole` is
    // set, else a float
    struct ModEvent
    {
        uint8_t from = 0, to = kToAll, count = 0;
        uint32_t id = 0;
        uint16_t whole = 0;
        uint32_t value[kMaxEventValues] = {}; // the bits
        double came = 0;                      // not sent: when it arrived here (sa_clock::nowMsF; 0: not from a session). The game may take it minutes later
        double cameOr(double now) const { return came > 0 ? came : now; }
        float real(int i) const
        {
            float f;
            std::memcpy(&f, &value[i], 4);
            return f;
        }
    };

    // the host's time of day and weather, once a second
    struct Clock
    {
        uint8_t set = 0, hour = 0, minute = 0, weather = 0, nextWeather = 0; // set 0: the host is not in the game yet
    };
    constexpr uint8_t kLastWeather = 22;
    // what the host has chosen for everybody
    enum Rules : uint8_t { NoTrainer = 1, PlayersHurt = 2, WholeMap = 4, AllRules = 7 };
    // [bully] more of the host's choices, in a byte of their own: a game that knows none of them, or not all, reads the rest of the Ping all the same (an unknown
    // bit in `rules` makes it drop the whole Ping)
    enum Choices : uint8_t { SharedStreets = 1, AllChoices = 1 };

    // A car or person of the game's own around the player who looks after it (src/game/sa_net_crowd.h)
    struct CrowdOne
    {
        enum : uint8_t { Car = 1, Dead = 2, Siren = 4, AllFlags = 7 };
        uint16_t id = 0;    // the sender's number for it
        uint8_t flags = 0;
        uint16_t model = 0; // a person's, or a car's 400..611
        uint16_t driver = 0; // a car's: the model of who drives it, 0: nobody
        uint8_t colour[2] = {};
        uint16_t health = 0;
        float pos[3] = {}, vel[3] = {}, quat[4] = {0, 0, 0, 1}; // a person's turn is a rotation too
    };
    constexpr size_t kCrowdOneBytes = 38, kCrowdMax = 28;
    struct CrowdPart
    {
        uint8_t from = 0;
        uint32_t time = 0; // ms on the sender's clock
        std::vector<CrowdOne> all;
    };

    struct Message
    {
        Type type = Type::Ping;
        uint32_t token = 0;
        uint32_t nonce = 0, gameVersion = 0; // Hello / Challenge / Welcome / Refuse
        uint64_t cookie = 0;                 // Hello / Challenge
        uint32_t newToken = 0;               // Welcome
        uint8_t playerId = 0, maxPlayers = 0; // Welcome
        Reason reason = Reason::None;        // Refuse / Leave
        uint32_t time = 0;                   // Ping / Pong
        uint8_t players = 0;                 // Ping: a bit each; Here: how many
        char names[kMaxPlayers][kNameBytes] = {}; // Ping; Here: the first
        uint32_t seq = 0;                    // Event / EventAck
        ModEvent event;                      // Event
        uint8_t salt[16] = {};               // Challenge
        uint8_t proof[16] = {};              // Hello / Welcome
        uint8_t who[32] = {};                // Hello
        uint64_t hostId = 0;                 // Challenge
        uint64_t hostNonce = 0;              // Welcome
        bool code = false;                   // Here
        Clock clock;                         // Ping
        uint8_t rules = 0;                   // Ping: Rules
        uint8_t choices = 0;                 // Ping: Choices
        CrowdPart crowd;                     // Crowd
        PlayerState state;                   // State
    };

    // the limits a State must keep to (the map is 6000 m wide; planes may leave it)
    constexpr float kMaxXY = 20000.0f, kMinZ = -1000.0f, kMaxZ = 5000.0f, kMaxSpeed = 400.0f, kPi = 3.14159265f;
    constexpr uint16_t kFirstVehicle = 400, kLastVehicle = 611;
    constexpr uint8_t kLastWeapon = 46;
    constexpr uint8_t kRadioOff = 12;

    // [bully] What a game's numbers may be: the disc's vehicles, weapons, people and weathers. The wire is the same for every game; only the check
    // differs, and the game's version in Hello keeps two games apart. San Andreas' are the constants above. A Crowd keeps San Andreas' (no other
    // game sends one).
    // What becomes of a message that waits while the game takes none (its pause menu, a loading screen): every one is kept, only the newest with the
    // same sender, number and `key`, or it is worth nothing after a second (a blow, a shot)
    struct Keep
    {
        enum How : uint8_t { Every, Last, Brief } how = Every;
        uint32_t key = 0;
    };
    struct Limits
    {
        uint16_t firstVehicle = kFirstVehicle, lastVehicle = kLastVehicle; // a State's model while InVehicle
        uint16_t skinBelow = kFirstVehicle;                                 // a State's skin
        uint8_t lastWeapon = kLastWeapon, lastWeather = kLastWeather;
        uint8_t mostPlayers = kMaxPlayers; // a host takes no more, itself included
        Keep (*keep)(const ModEvent &) = nullptr; // nullptr: every one. Called by any thread that serves the session
    };
    inline constexpr Limits kSanAndreas{};

    // the datagram length of a type; 0: no such type
    inline size_t messageBytes(Type t)
    {
        switch (t)
        {
        case Type::Hello: return kHelloBytes;
        case Type::Challenge: return kHeaderBytes + 36;
        case Type::Welcome: return kHeaderBytes + 36;
        case Type::Refuse: return kHeaderBytes + 8;
        case Type::Ping: return kHeaderBytes + 8 + kMaxPlayers * kNameBytes + 8;
        case Type::Pong: return kHeaderBytes + 8;
        case Type::State: return kStateBytes;
        case Type::Leave: return kHeaderBytes + 4;
        case Type::Look: return kHelloBytes;
        case Type::Here: return kHeaderBytes + 12 + kNameBytes;
        case Type::Event: return kHeaderBytes + 16 + 4 * kMaxEventValues;
        case Type::EventAck: return kHeaderBytes + 8;
        case Type::Crowd: return kHeaderBytes + 8; // and kCrowdOneBytes for each
        }
        return 0;
    }

    static_assert(kMaxPlayers <= 8, "Ping's players, Session::players(): a bit for each player in one byte");
    static_assert(kHeaderBytes + 8 + kMaxPlayers * kNameBytes + 8 + 24 <= kMaxBytes && kHeaderBytes + 8 + kCrowdMax * kCrowdOneBytes + 24 <= kMaxBytes,
                  "a Ping and a full Crowd, sealed, fit into one datagram");

    inline bool nameLetter(char c)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '_' || c == '-';
    }
    // what a player typed, as a name that may be sent: other letters left out, no blanks at the ends, 15 letters at most; "" is none
    inline std::string playerNameFrom(const std::string &typed)
    {
        std::string n;
        for (char c : typed)
            if (nameLetter(c) && (c != ' ' || (!n.empty() && n.back() != ' ')) && n.size() + 1 < kNameBytes)
                n += c;
        while (!n.empty() && n.back() == ' ')
            n.pop_back();
        return n;
    }
    // a name for somebody who has not typed one; `pick`: any number
    inline std::string randomName(uint32_t pick)
    {
        static const std::string kWords = "pickle tofu biscuit moose waffle gravel noodle badger turnip rocket pebble mango walrus socks pepper falafel "
                                          "goose marble donut cactus otter radish toast panda hammer kebab lizard muffin pigeon sprout teapot wombat ";
        const uint32_t n = static_cast<uint32_t>(std::count(kWords.begin(), kWords.end(), ' '));
        size_t at = 0;
        for (uint32_t skip = pick % n; skip; --skip)
            at = kWords.find(' ', at) + 1;
        return kWords.substr(at, kWords.find(' ', at) - at) + std::to_string(10 + pick / n % 90);
    }
    inline void writeName(char (&to)[kNameBytes], const std::string &name)
    {
        std::memset(to, 0, kNameBytes);
        const std::string n = playerNameFrom(name);
        std::memcpy(to, n.data(), n.size());
    }
    // a name field as it arrived: allowed letters, then zeros to the end (the last byte always is one)
    inline bool validName(const char (&n)[kNameBytes])
    {
        size_t len = 0;
        while (len < kNameBytes && n[len])
            if (!nameLetter(n[len++]))
                return false;
        if (len == kNameBytes)
            return false;
        for (size_t i = len; i < kNameBytes; ++i)
            if (n[i])
                return false;
        return playerNameFrom(n) == n;
    }

    // a finite number in lo..hi (NaN and infinity are neither)
    inline bool inRange(float v, float lo, float hi) { return v >= lo && v <= hi; }

    // every field of a State that the game may act on is in its range
    inline bool validState(const PlayerState &s, const Limits &lim = kSanAndreas)
    {
        if (s.id >= kMaxPlayers || (s.flags & ~PlayerState::AllFlags) || s.weapon > lim.lastWeapon || s.radio > kRadioOff || s.skin >= lim.skinBelow || !inRange(s.heading, -3.2f, 3.2f))
            return false;
        if (!inRange(s.pos[0], -kMaxXY, kMaxXY) || !inRange(s.pos[1], -kMaxXY, kMaxXY) || !inRange(s.pos[2], kMinZ, kMaxZ))
            return false;
        for (float v : s.vel)
            if (!inRange(v, -kMaxSpeed, kMaxSpeed))
                return false;
        if (s.flags & PlayerState::Watching && (!(s.flags & PlayerState::Through) || s.flags & (PlayerState::InVehicle | PlayerState::Firing | PlayerState::Aiming)))
            return false;
        if (!inRange(s.aim[0], -3.2f, 3.2f) || !inRange(s.aim[1], -1.6f, 1.6f))
            return false;
        if (!(s.flags & PlayerState::InVehicle))
            return true;
        if (s.seat && (s.ride >= kMaxPlayers || s.ride == s.id))
            return false;
        float len = 0;
        for (float q : s.quat)
        {
            if (!inRange(q, -1.01f, 1.01f))
                return false;
            len += q * q;
        }
        return s.model >= lim.firstVehicle && s.model <= lim.lastVehicle && s.carHealth <= 2000 && s.seat <= 8 && inRange(len, 0.9f, 1.1f);
    }
    // players that exist, and every float is a finite number
    inline bool validEvent(const ModEvent &e)
    {
        if (e.from >= kMaxPlayers || (e.to >= kMaxPlayers && e.to != kToAll) || e.to == e.from || e.count > kMaxEventValues || (e.whole >> e.count))
            return false;
        for (int i = 0; i < kMaxEventValues; ++i)
            if (i >= e.count ? e.value[i] != 0 : !(e.whole >> i & 1) && !std::isfinite(e.real(i)))
                return false;
        return true;
    }

    namespace detail
    {
        inline float leF32(const uint8_t *p)
        {
            const uint32_t bits = sa_util::le32(p);
            float v;
            std::memcpy(&v, &bits, 4);
            return v;
        }
        inline void putQuat(std::vector<uint8_t> &o, const float q[4])
        {
            for (int i = 0; i < 4; ++i)
                sa_util::putLe16(o, static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::fmax(-1.0f, std::fmin(1.0f, q[i])) * 32767.0f))));
        }
        inline void getQuat(const uint8_t *p, float q[4])
        {
            for (int i = 0; i < 4; ++i)
                q[i] = static_cast<float>(static_cast<int16_t>(sa_util::le16(p + 2 * i))) / 32767.0f;
        }
        // the 68 bytes of a State after the header
        inline void encodeState(std::vector<uint8_t> &o, const PlayerState &s)
        {
            o.push_back(s.id), o.push_back(s.area), o.push_back(s.weapon), o.push_back(s.seat);
            sa_util::putLe32(o, s.seq);
            sa_util::putLe32(o, s.time);
            sa_util::putLe16(o, s.flags);
            o.push_back(s.health), o.push_back(s.armour);
            for (float v : s.pos)
                sa_util::putLeF32(o, v);
            for (float v : s.vel)
                sa_util::putLeF32(o, v);
            sa_util::putLeF32(o, s.heading);
            sa_util::putLe16(o, s.model);
            sa_util::putLe16(o, s.carHealth);
            o.push_back(s.colour[0]), o.push_back(s.colour[1]);
            o.push_back(s.ride), o.push_back(s.radio);
            putQuat(o, s.quat); // 16 bits each: 32767 = 1.0
            for (float a : s.aim) // 10000 = 1 radian
                sa_util::putLe16(o, static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::fmax(-3.2f, std::fmin(3.2f, a)) * 10000.0f))));
            sa_util::putLe16(o, s.skin);
            o.push_back(s.taken), o.push_back(s.fullHealth);
        }
        inline void decodeState(const uint8_t *p, PlayerState &s)
        {
            s.id = p[0], s.area = p[1], s.weapon = p[2], s.seat = p[3];
            s.seq = sa_util::le32(p + 4), s.time = sa_util::le32(p + 8), s.flags = sa_util::le16(p + 12);
            s.health = p[14], s.armour = p[15];
            for (int i = 0; i < 3; ++i)
                s.pos[i] = leF32(p + 16 + 4 * i), s.vel[i] = leF32(p + 28 + 4 * i);
            s.heading = leF32(p + 40);
            s.model = sa_util::le16(p + 44), s.carHealth = sa_util::le16(p + 46);
            s.colour[0] = p[48], s.colour[1] = p[49], s.ride = p[50], s.radio = p[51];
            for (int i = 0; i < 2; ++i)
                s.aim[i] = static_cast<float>(static_cast<int16_t>(sa_util::le16(p + 60 + 2 * i))) / 10000.0f;
            getQuat(p + 52, s.quat);
            s.skin = sa_util::le16(p + 64), s.taken = p[66], s.fullHealth = p[67];
        }
        // a Crowd after the header: u8 from, u8 count, u16 0, u32 time, then for each: u16 id, u8 flags, u8 0, u16 model, u16 driver,
        // u8 colours[2], u16 health, f32 pos[3], i16 vel[3] (50 = 1 m/s), i16 quat[4]
        inline void encodeCrowd(std::vector<uint8_t> &o, const CrowdPart &c)
        {
            const size_t n = c.all.size() < kCrowdMax ? c.all.size() : kCrowdMax;
            o.push_back(c.from), o.push_back(static_cast<uint8_t>(n));
            sa_util::putLe16(o, 0);
            sa_util::putLe32(o, c.time);
            for (size_t k = 0; k < n; ++k)
            {
                const CrowdOne &e = c.all[k];
                sa_util::putLe16(o, e.id);
                o.push_back(e.flags), o.push_back(0);
                sa_util::putLe16(o, e.model), sa_util::putLe16(o, e.driver);
                o.push_back(e.colour[0]), o.push_back(e.colour[1]);
                sa_util::putLe16(o, e.health);
                for (float v : e.pos)
                    sa_util::putLeF32(o, v);
                for (float v : e.vel)
                    sa_util::putLe16(o, static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::fmax(-400.0f, std::fmin(400.0f, v)) * 50.0f))));
                putQuat(o, e.quat);
            }
        }
        // false: something in it is outside its range
        inline bool decodeCrowd(const uint8_t *p, size_t n, CrowdPart &c)
        {
            c.from = p[0];
            const size_t count = p[1];
            if (c.from >= kMaxPlayers || count > kCrowdMax || n != 8 + count * kCrowdOneBytes)
                return false;
            c.time = sa_util::le32(p + 4);
            for (const uint8_t *q = p + 8; q < p + n; q += kCrowdOneBytes)
            {
                CrowdOne e;
                e.id = sa_util::le16(q), e.flags = q[2], e.model = sa_util::le16(q + 4), e.driver = sa_util::le16(q + 6);
                e.colour[0] = q[8], e.colour[1] = q[9], e.health = sa_util::le16(q + 10);
                for (int i = 0; i < 3; ++i)
                    e.pos[i] = leF32(q + 12 + 4 * i), e.vel[i] = static_cast<float>(static_cast<int16_t>(sa_util::le16(q + 24 + 2 * i))) / 50.0f;
                getQuat(q + 30, e.quat);
                const bool car = e.flags & CrowdOne::Car;
                float len = 0;
                for (float v : e.quat)
                    len += v * v;
                if ((e.flags & ~CrowdOne::AllFlags) || !inRange(e.pos[0], -kMaxXY, kMaxXY) || !inRange(e.pos[1], -kMaxXY, kMaxXY) ||
                    !inRange(e.pos[2], kMinZ, kMaxZ) || !inRange(len, 0.9f, 1.1f) || e.health > 2000 || e.driver >= kFirstVehicle ||
                    (car ? e.model < kFirstVehicle || e.model > kLastVehicle : e.model == 0 || e.model >= kFirstVehicle))
                    return false;
                for (float v : e.vel)
                    if (!inRange(v, -kMaxSpeed, kMaxSpeed))
                        return false;
                c.all.push_back(e);
            }
            return true;
        }
        // the bytes of an Event after its number
        inline void encodeEvent(std::vector<uint8_t> &o, const ModEvent &e)
        {
            o.push_back(e.from), o.push_back(e.to), o.push_back(e.count), o.push_back(0);
            sa_util::putLe32(o, e.id);
            sa_util::putLe16(o, e.whole);
            sa_util::putLe16(o, 0);
            for (uint32_t v : e.value)
                sa_util::putLe32(o, v);
        }
        inline void decodeEvent(const uint8_t *p, ModEvent &e)
        {
            e.from = p[0], e.to = p[1], e.count = p[2];
            e.id = sa_util::le32(p + 4), e.whole = sa_util::le16(p + 8);
            for (int i = 0; i < kMaxEventValues; ++i)
                e.value[i] = sa_util::le32(p + 12 + 4 * i);
        }
    }

    // the datagram of `m`
    inline std::vector<uint8_t> encodeMessage(const Message &m)
    {
        std::vector<uint8_t> o;
        o.reserve(kMaxBytes);
        sa_util::putLe32(o, kMagic);
        sa_util::putLe16(o, kProtocol);
        o.push_back(static_cast<uint8_t>(m.type)), o.push_back(0);
        sa_util::putLe32(o, m.token);
        switch (m.type)
        {
        case Type::Hello:
            sa_util::putLe32(o, m.nonce), sa_util::putLe32(o, m.gameVersion), sa_util::putLe64(o, m.cookie);
            o.insert(o.end(), m.proof, m.proof + 16), o.insert(o.end(), m.who, m.who + 32);
            break;
        case Type::Challenge: sa_util::putLe32(o, m.nonce), sa_util::putLe64(o, m.cookie), o.insert(o.end(), m.salt, m.salt + 16), sa_util::putLe64(o, m.hostId); break;
        case Type::Welcome:
            sa_util::putLe32(o, m.nonce), sa_util::putLe32(o, m.newToken);
            o.push_back(m.playerId), o.push_back(m.maxPlayers), o.push_back(0), o.push_back(0);
            sa_util::putLe64(o, m.hostNonce), o.insert(o.end(), m.proof, m.proof + 16);
            break;
        case Type::Refuse:
            sa_util::putLe32(o, m.nonce);
            o.push_back(static_cast<uint8_t>(m.reason));
            break;
        case Type::Ping:
            sa_util::putLe32(o, m.time);
            o.push_back(m.players), o.push_back(0), o.push_back(0), o.push_back(0);
            for (const char(&n)[kNameBytes] : m.names)
                o.insert(o.end(), n, n + kNameBytes);
            for (uint8_t v : {m.clock.set, m.clock.hour, m.clock.minute, m.clock.weather, m.clock.nextWeather, m.rules, m.choices})
                o.push_back(v);
            break;
        case Type::Pong: sa_util::putLe32(o, m.time); break;
        case Type::State: detail::encodeState(o, m.state); break;
        case Type::Leave: o.push_back(static_cast<uint8_t>(m.reason)); break;
        case Type::Look: sa_util::putLe32(o, m.nonce); break;
        case Type::Here:
            sa_util::putLe32(o, m.nonce), sa_util::putLe32(o, m.gameVersion);
            o.push_back(m.players), o.push_back(m.maxPlayers), o.push_back(m.code ? 1 : 0), o.push_back(0);
            o.insert(o.end(), m.names[0], m.names[0] + kNameBytes);
            break;
        case Type::Event: sa_util::putLe32(o, m.seq), detail::encodeEvent(o, m.event); break;
        case Type::EventAck: sa_util::putLe32(o, m.seq); break;
        case Type::Crowd: detail::encodeCrowd(o, m.crowd); return o;
        }
        o.resize(messageBytes(m.type), 0);
        return o;
    }

    enum class Decoded { Ok, Bad, OtherProtocol }; // OtherProtocol: a Hello of another kProtocol (the host answers with a Refuse)

    // the message in `n` bytes at `p`; `out` is only complete when the answer is Ok (OtherProtocol: type and nonce)
    inline Decoded decodeMessage(const uint8_t *p, size_t n, Message &out, const Limits &lim = kSanAndreas)
    {
        out = Message{};
        if (!p || n < kHeaderBytes || n > kMaxBytes || sa_util::le32(p) != kMagic)
            return Decoded::Bad;
        out.type = static_cast<Type>(p[6]);
        out.token = sa_util::le32(p + 8);
        const uint8_t *b = p + kHeaderBytes;
        if (sa_util::le16(p + 4) != kProtocol)
        {
            // every version's Hello and Refuse start the same way, so the two sides can say why they do not fit
            if ((out.type != Type::Hello && out.type != Type::Refuse) || n < kHeaderBytes + 4)
                return Decoded::Bad;
            out.nonce = sa_util::le32(b);
            return Decoded::OtherProtocol;
        }
        if (messageBytes(out.type) == 0 || (out.type == Type::Crowd ? n < messageBytes(out.type) : n != messageBytes(out.type)))
            return Decoded::Bad;
        auto reason = [&](uint8_t v) {
            out.reason = static_cast<Reason>(v);
            return v < static_cast<uint8_t>(Reason::Count) ? Decoded::Ok : Decoded::Bad;
        };
        switch (out.type)
        {
        case Type::Hello: out.nonce = sa_util::le32(b), out.gameVersion = sa_util::le32(b + 4), out.cookie = sa_util::le64(b + 8), std::memcpy(out.proof, b + 16, 16), std::memcpy(out.who, b + 32, 32); break;
        case Type::Challenge: out.nonce = sa_util::le32(b), out.cookie = sa_util::le64(b + 4), std::memcpy(out.salt, b + 12, 16), out.hostId = sa_util::le64(b + 28); break;
        case Type::Welcome:
            out.nonce = sa_util::le32(b), out.newToken = sa_util::le32(b + 4), out.playerId = b[8], out.maxPlayers = b[9];
            out.hostNonce = sa_util::le64(b + 12), std::memcpy(out.proof, b + 20, 16);
            if (!out.newToken || out.playerId == 0 || out.playerId >= kMaxPlayers || out.maxPlayers > kMaxPlayers)
                return Decoded::Bad;
            break;
        case Type::Refuse: out.nonce = sa_util::le32(b); return reason(b[4]);
        case Type::Ping:
            out.time = sa_util::le32(b), out.players = b[4];
            for (int i = 0; i < kMaxPlayers; ++i)
            {
                std::memcpy(out.names[i], b + 8 + kNameBytes * static_cast<size_t>(i), kNameBytes);
                if (!validName(out.names[i]))
                    return Decoded::Bad;
            }
            {
                const uint8_t *c = b + 8 + kMaxPlayers * kNameBytes;
                out.clock = {c[0], c[1], c[2], c[3], c[4]};
                out.rules = c[5];
                out.choices = c[6] & AllChoices;
                if (c[5] & ~AllRules || c[0] > 1 || c[1] > 23 || c[2] > 59 || c[3] > lim.lastWeather || c[4] > lim.lastWeather)
                    return Decoded::Bad;
            }
            break;
        case Type::Pong: out.time = sa_util::le32(b); break;
        case Type::State:
            detail::decodeState(b, out.state);
            return validState(out.state, lim) ? Decoded::Ok : Decoded::Bad;
        case Type::Leave: return reason(b[0]);
        case Type::Look: out.nonce = sa_util::le32(b); break;
        case Type::Here:
            out.nonce = sa_util::le32(b), out.gameVersion = sa_util::le32(b + 4), out.players = b[8], out.maxPlayers = b[9];
            out.code = b[10] != 0;
            std::memcpy(out.names[0], b + 12, kNameBytes);
            if (out.players > kMaxPlayers || out.maxPlayers > kMaxPlayers || !validName(out.names[0]))
                return Decoded::Bad;
            break;
        case Type::Event:
            out.seq = sa_util::le32(b);
            detail::decodeEvent(b + 4, out.event);
            return validEvent(out.event) ? Decoded::Ok : Decoded::Bad;
        case Type::EventAck: out.seq = sa_util::le32(b); break;
        case Type::Crowd: return detail::decodeCrowd(b, n - kHeaderBytes, out.crowd) ? Decoded::Ok : Decoded::Bad;
        }
        return Decoded::Ok;
    }
}
