// [sa] See meet.h.
#include "net/meet.h"

#include "net/meet_address.h"
#include "net/meet_games.h"
#include "util/bytes.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <thread>

namespace sa_net
{
    namespace
    {
        constexpr int kMeetRounds = 200000;
        constexpr uint8_t kBoxVersion = 1;
        constexpr double kStunAgainMs = 500.0, kStunKeepMs = 25000.0, kStunWaitMs = 2500.0; // kStunKeepMs: routers forget a way nobody uses, some after 30 s
        constexpr int kStunTries = 6;
        constexpr double kPunchMs = 500.0, kPunchSlowMs = 1000.0, kPunchFastForMs = 10000.0, kPunchForMs = 30000.0, kPunchesPerSecond = 40.0;
        constexpr double kRoundMs = 25000.0, kNoWayMs = 15000.0, kNoWaySureMs = 5000.0;
        constexpr size_t kMostPeers = 8;

        uint64_t randomNumber()
        {
            std::random_device r;
            uint64_t n = 0;
            while (!n)
                n = static_cast<uint64_t>(r()) << 32 | r();
            return n;
        }
        std::string hexDigits(const uint8_t *p, size_t n)
        {
            std::string s;
            for (size_t i = 0; i < n; ++i)
                s += "0123456789abcdef"[p[i] >> 4], s += "0123456789abcdef"[p[i] & 15];
            return s;
        }
        bool isHex(const std::string &s, size_t digits)
        {
            return s.size() == digits && s.find_first_not_of("0123456789abcdef") == std::string::npos;
        }
        Key meetKey(const Key &k, const char *what) { return seal::Hmac(k.data(), k.size()).add(what, std::strlen(what)).done(); }

        std::string sealBox(const Key &k, std::vector<uint8_t> plain, size_t bytes)
        {
            std::vector<uint8_t> all(16);
            for (size_t i = 0; i < 16; i += 8)
            {
                const uint64_t r = randomNumber();
                std::memcpy(all.data() + i, &r, 8);
            }
            const Key own = seal::Hmac(k.data(), k.size()).add(all.data(), 16).done(); // a key of its own for each box
            plain.resize(bytes, 0);
            all.insert(all.end(), plain.begin(), plain.end());
            const std::vector<uint8_t> box = seal::sealUp(own, 1, all, 16);
            return hexDigits(box.data(), box.size());
        }
        bool openBox(const Key &k, const std::string &hex, size_t bytes, std::vector<uint8_t> &plain)
        {
            if (!isHex(hex, 2 * (bytes + kBoxExtra)))
                return false;
            std::vector<uint8_t> box;
            const auto value = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            for (size_t i = 0; i < hex.size(); i += 2)
                box.push_back(static_cast<uint8_t>(value(hex[i]) << 4 | value(hex[i + 1])));
            const Key own = seal::Hmac(k.data(), k.size()).add(box.data(), 16).done();
            uint64_t number = 0;
            if (!seal::openSealed(own, box.data(), box.size(), 16, number, plain))
                return false;
            plain.erase(plain.begin(), plain.begin() + 16);
            return plain[0] == kBoxVersion;
        }
        bool sameCard(const MeetCard &a, const MeetCard &b)
        {
            return a.name == b.name && a.players == b.players && a.maxPlayers == b.maxPlayers && a.gameVersion == b.gameVersion && a.locked == b.locked;
        }
        // The host's knock: a STUN indication, which nobody answers, with a proof that the code is known. The sender's address is the news in it.
        std::vector<uint8_t> punch(const Key &k)
        {
            std::vector<uint8_t> d = {0x00, 0x11, 0x00, 20};
            sa_util::putBe32(d, kStunCookie);
            for (int i = 0; i < 2; ++i)
                sa_util::putLe64(d, randomNumber());
            d.resize(20);
            const Key tag = seal::Hmac(k.data(), k.size()).add(d.data() + 8, 12).done();
            d.insert(d.end(), {0x80, 0x22, 0x00, 16});
            d.insert(d.end(), tag.begin(), tag.begin() + 16);
            return d;
        }
        bool punchIsReal(const Key &k, const std::vector<uint8_t> &d)
        {
            return d.size() == 40 && d[0] == 0x00 && d[1] == 0x11 &&
                   seal::equalBytes(seal::Hmac(k.data(), k.size()).add(d.data() + 8, 12).done().data(), d.data() + 24, 16);
        }
    }

    MeetKeys meetKeys(const std::string &code)
    {
        static const char kSalt[] = "San Andreas meeting point 1";
        const Key all = seal::stretch(cleanCode(code), reinterpret_cast<const uint8_t *>(kSalt), sizeof kSalt - 1, kMeetRounds);
        MeetKeys k;
        k.room = hexDigits(meetKey(all, "room").data(), 16);
        k.card = meetKey(all, "card"), k.host = meetKey(all, "host"), k.guest = meetKey(all, "guest"), k.punch = meetKey(all, "punch");
        return k;
    }

    // version, changing, how many, 0, u64 session, u64 guest, then for each way: u8 4 (IPv4; 6 is kept for IPv6), u32 ip, u16 port
    std::string sealWays(const Key &k, const MeetWays &w)
    {
        const size_t n = std::min(w.at.size(), kMostWays);
        std::vector<uint8_t> p = {kBoxVersion, static_cast<uint8_t>(w.changing), static_cast<uint8_t>(n), 0};
        sa_util::putLe64(p, w.session), sa_util::putLe64(p, w.guest);
        for (size_t i = 0; i < n; ++i)
            p.push_back(4), sa_util::putLe32(p, w.at[i].ip), sa_util::putLe16(p, w.at[i].port);
        return sealBox(k, std::move(p), kWaysBytes);
    }
    bool openWays(const Key &k, const std::string &hex, MeetWays &w)
    {
        w = {};
        std::vector<uint8_t> p;
        if (!openBox(k, hex, kWaysBytes, p) || p[2] > kMostWays)
            return false;
        w.changing = p[1] != 0, w.session = sa_util::le64(p.data() + 4), w.guest = sa_util::le64(p.data() + 12);
        for (size_t i = 0; i < p[2]; ++i)
            if (const uint8_t *q = p.data() + 20 + 7 * i; q[0] == 4)
                w.at.push_back({sa_util::le32(q + 1), sa_util::le16(q + 5)});
        return true;
    }
    // version, players, most players, locked, u32 the game's version, u64 session, name[16], the version as text[12], the game's number.
    // (0.1.2 reads up to the name and leaves the rest, and has zeros there.)
    std::string sealCard(const Key &k, const MeetCard &c, uint64_t session)
    {
        std::vector<uint8_t> p = {kBoxVersion, static_cast<uint8_t>(c.players), static_cast<uint8_t>(c.maxPlayers), static_cast<uint8_t>(c.locked)};
        sa_util::putLe32(p, c.gameVersion), sa_util::putLe64(p, session);
        char name[kNameBytes];
        writeName(name, c.name);
        p.insert(p.end(), name, name + kNameBytes);
        if (const MeetGame *const g = meetGame(c.game); g && c.version.size() <= kCardVersionBytes)
        {
            p.insert(p.end(), c.version.begin(), c.version.end());
            p.resize(32 + kCardVersionBytes, 0);
            p.push_back(g->number);
        }
        return sealBox(k, std::move(p), kCardBytes);
    }
    bool openCard(const Key &k, const std::string &hex, MeetCard &c, uint64_t &session)
    {
        c = {};
        std::vector<uint8_t> p;
        if (!openBox(k, hex, kCardBytes, p) || p[1] > kMaxPlayers || p[2] > kMaxPlayers)
            return false;
        char name[kNameBytes];
        std::memcpy(name, p.data() + 16, kNameBytes);
        if (!validName(name))
            return false;
        c.name = name, c.players = p[1], c.maxPlayers = p[2], c.locked = p[3] != 0, c.gameVersion = sa_util::le32(p.data() + 4);
        session = sa_util::le64(p.data() + 8);
        std::string said;
        for (size_t i = 32; i < 32 + kCardVersionBytes && p[i]; ++i)
            said += static_cast<char>(p[i]);
        if (!std::all_of(said.begin(), said.end(), [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '-'; }))
            said.clear(); // the player will read it
        gameOfNumber(c.gameVersion, p[32 + kCardVersionBytes], said, c.game, c.version);
        return true;
    }

    // "ok SECONDS[ word]", then one box in each line; anything else is no answer
    bool readAnswer(const std::string &body, size_t boxDigits, MeetAnswer &a)
    {
        a = {};
        std::vector<std::string> lines(1);
        for (char c : body)
            if (c == '\n')
                lines.emplace_back();
            else
                lines.back() += c;
        if (lines.size() < 2 || lines.size() > 2 + kMostPeers || !lines.back().empty() || lines[0].compare(0, 3, "ok ") != 0)
            return false;
        const std::string first = lines[0].substr(3);
        const size_t digits = std::min(first.find(' '), first.size());
        if (digits == 0 || digits > 3 || first.find_first_not_of("0123456789") < digits)
            return false;
        for (size_t i = 0; i < digits; ++i)
            a.again = a.again * 10 + (first[i] - '0');
        a.again = std::clamp(a.again, 3, 60);
        a.word = digits < first.size() ? first.substr(digits + 1) : std::string();
        // "seen", "waiting": a guest's box; else the section the card was in ("old": the one of the requests that name no game)
        if (!a.word.empty() && a.word != "seen" && a.word != "waiting" && a.word != "old" &&
            std::none_of(std::begin(kMeetGames), std::end(kMeetGames), [&a](const MeetGame &g) { return a.word == g.section; }))
            return false;
        for (size_t i = 1; i + 1 < lines.size(); ++i)
        {
            if (!isHex(lines[i], boxDigits))
                return false;
            a.boxes.push_back(lines[i]);
        }
        return true;
    }

    bool playersAddress(const Address &a)
    {
        static const struct
        {
            uint32_t net;
            int bits;
        } kNever[] = {{0x00000000u, 8}, {0x7F000000u, 8}, {0xA9FE0000u, 16}, {0xC0000000u, 24}, {0xC0000200u, 24}, {0xC0586300u, 24},
                      {0xC6120000u, 15}, {0xC6336400u, 24}, {0xCB007100u, 24}, {0xE0000000u, 4}, {0xF0000000u, 4}};
        return a.port >= 1024 && std::none_of(std::begin(kNever), std::end(kNever), [&a](const auto &n) { return inNet(a.ip, n.net, n.bits); });
    }

    std::vector<uint8_t> stunQuestion(const std::array<uint8_t, 12> &id)
    {
        std::vector<uint8_t> d = {0x00, 0x01, 0x00, 0x00};
        sa_util::putBe32(d, kStunCookie);
        d.insert(d.end(), id.begin(), id.end());
        return d;
    }
    bool stunAnswer(const std::vector<uint8_t> &d, const std::array<uint8_t, 12> &id, Address &own)
    {
        if (d.size() < 20 || d[0] != 0x01 || d[1] != 0x01 || static_cast<size_t>(d[2] << 8 | d[3]) != d.size() - 20 || !std::equal(id.begin(), id.end(), d.begin() + 8))
            return false;
        for (size_t at = 20; at + 4 <= d.size();)
        {
            const unsigned type = static_cast<unsigned>(d[at] << 8 | d[at + 1]);
            const size_t n = static_cast<size_t>(d[at + 2] << 8 | d[at + 3]);
            if (at + 4 + n > d.size())
                return false;
            const uint8_t *v = d.data() + at + 4;
            if (type == 0x0020 && n == 8 && v[1] == 1) // XOR-MAPPED-ADDRESS, IPv4
            {
                own.port = static_cast<uint16_t>((v[2] << 8 | v[3]) ^ (kStunCookie >> 16));
                own.ip = sa_util::be32(v + 4) ^ kStunCookie;
                return own.port != 0;
            }
            at += 4 + (n + 3) / 4 * 4;
        }
        return false;
    }

    // ---- the thread ----
    struct Meet::Work
    {
        struct Job
        {
            std::string what, form; // what: host, join, gone; "stun": look the host up
        };
        struct Done
        {
            std::string what;
            sa_https::Response answer;
            std::vector<uint32_t> ips;
            MeetKeys keys;
            int more = 0; // requests besides the one
        };
        std::mutex mutex;
        std::condition_variable news;
        std::deque<Job> todo;
        std::deque<Done> done;
        bool busy = true, quit = false, over = false, host = false;
        std::atomic<bool> cancel{false};
        std::string url, code, room, section; // section "": there is none for this game
        std::atomic<bool> old{false};         // asked without a section; the other thread changes it only between two requests
        Transport transport;

        sa_https::Response request(const Job &j, int seconds, int &more)
        {
            sa_https::Response a = send(j, seconds);
            // Only this exact answer is a server that does not know the section. A lost request or a page of somebody in between is not: the two players would look past each other
            if (!old && a.error == sa_https::Error::None && a.status == 400 && a.body == "bad\n")
                old = true, ++more, a = send(j, seconds);
            return a;
        }
        sa_https::Response send(const Job &j, int seconds)
        {
            sa_https::Request r;
            r.url = url + (old ? std::string("/v1/") : "/v2/" + section + "/") + j.what;
            r.method = "POST", r.formBody = j.form;
            r.userAgent = "GTASARecompiled-meeting";
            r.timeoutSeconds = seconds, r.maxBytes = 8192, r.maxRedirects = 0;
            r.allowLoopbackHttp = url.rfind("http://127.0.0.1:", 0) == 0;
            std::string scheme, host_, port, path;
            if (sa_https::splitUrl(url, r.allowLoopbackHttp, scheme, host_, port, path))
                r.allowHosts = {host_};
            return transport(r, &cancel);
        }
        void run()
        {
            {
                Done d;
                d.what = "keys", d.keys = meetKeys(code);
                std::lock_guard<std::mutex> lock(mutex);
                sa_https::wipe(code);
                room = d.keys.room, busy = false;
                done.push_back(std::move(d));
            }
            bool opened = false; // the room may exist
            for (;;)
            {
                Job j;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    news.wait(lock, [this] { return quit || !todo.empty(); });
                    if (quit)
                        break;
                    j = std::move(todo.front());
                    todo.pop_front();
                    busy = true;
                }
                Done d;
                d.what = j.what;
                if (j.what == "stun")
                    d.ips = lookUpHost(kStunHost);
                else
                    opened |= host, d.answer = request(j, 10, d.more);
                std::lock_guard<std::mutex> lock(mutex);
                busy = false;
                done.push_back(std::move(d));
            }
            if (int more = 0; opened)
                cancel = false, (void)request({"gone", "room=" + room}, 3, more);
            std::lock_guard<std::mutex> lock(mutex);
            over = true;
            news.notify_all();
        }
    };

    Meet::Meet() = default;
    Meet::~Meet() { stop(); }

    bool Meet::start(bool host, const std::string &code, uint32_t gameVersion, Setup setup)
    {
        stop();
        *this = Meet();
        if (setup.url.empty() || !fits(code))
            return false;
        m_setup = std::move(setup);
        m_host = host, m_version = gameVersion, m_state = Meeting::Asking;
        m_session = host ? randomNumber() : 0;
        m_work = std::make_shared<Work>();
        m_work->url = m_setup.url, m_work->code = code, m_work->transport = m_setup.transport, m_work->host = host;
        if (const MeetGame *const g = meetGame(m_setup.game))
            m_work->section = g->section;
        m_work->old = m_work->section.empty();
        std::thread([w = m_work] { w->run(); }).detach();
        return true;
    }
    void Meet::stop()
    {
        m_state = Meeting::Off;
        if (!m_work)
            return;
        std::lock_guard<std::mutex> lock(m_work->mutex);
        m_work->quit = true, m_work->cancel = true;
        m_work->news.notify_all();
    }
    void Meet::waitGone(double ms)
    {
        if (!m_work)
            return;
        std::unique_lock<std::mutex> lock(m_work->mutex);
        m_work->news.wait_for(lock, std::chrono::duration<double, std::milli>(ms), [this] { return m_work->over; });
    }
    void Meet::ask(const char *what, std::string form)
    {
        std::lock_guard<std::mutex> lock(m_work->mutex);
        m_work->todo.push_back({what, std::move(form)});
        m_work->busy = true;
        m_work->news.notify_all();
        m_requests += std::strcmp(what, "stun") != 0;
    }
    void Meet::failed(double now)
    {
        m_next = now + 1000.0 * std::min(60, 5 << std::min(m_fails++, 4));
        m_state = Meeting::Silent;
    }

    // ---- STUN: our address as the internet sees it, and the way through the router kept open ----
    void Meet::stunPoll(Session &s, double now)
    {
        if (m_stun.empty())
            return;
        Address from;
        std::vector<uint8_t> d;
        while (s.takeAside(from, d))
        {
            if (!m_host && m_accepted && punchIsReal(m_keys.punch, d) && (playersAddress(from) || m_setup.loopback))
                s.addWay(from); // the host came through, perhaps from a port it could not know
            for (Stun &t : m_stun)
                if (Address own; from == t.at && stunAnswer(d, t.id, own) && (m_setup.loopback || (playersAddress(own) && !privateRange(own.ip))))
                    t.own = own, t.tries = 0, t.next = now + kStunKeepMs, t.id = {};
        }
        for (Stun &t : m_stun)
            if (now >= t.next)
            {
                if (t.tries == 0)
                {
                    const uint64_t r[2] = {randomNumber(), randomNumber()};
                    std::memcpy(t.id.data(), r, t.id.size());
                }
                t.next = now + (++t.tries < kStunTries ? kStunAgainMs : kStunKeepMs);
                if (t.tries >= kStunTries)
                    t.tries = 0;
                s.sendAside(t.at, stunQuestion(t.id), now);
            }
    }
    std::vector<Address> Meet::ownWays(const Session &s) const
    {
        std::vector<Address> all;
        for (const Stun &t : m_stun)
            if (t.own.port && all.size() < 2 && std::find(all.begin(), all.end(), t.own) == all.end())
                all.push_back(t.own);
        if (const uint16_t port = s.port())
            for (const Network &n : m_nets)
                if (all.size() < kMostWays)
                    all.push_back({n.ip, port});
        return all;
    }
    // Worth a try: an address on the internet, or one at home when both are behind the same router or in the same network
    bool Meet::reachable(const Address &a, bool sameHome) const
    {
        if (m_setup.loopback)
            return a.port != 0;
        if (!playersAddress(a))
            return false;
        if (!privateRange(a.ip) && !vpnRange(a.ip))
            return true;
        return sameHome || std::any_of(m_nets.begin(), m_nets.end(), [&a](const Network &n) { return (n.mask && ((n.ip ^ a.ip) & n.mask) == 0) || (n.vpn && vpnRange(n.ip) && vpnRange(a.ip)); });
    }
    bool Meet::mayPunch(double now)
    {
        m_budget = std::min(kPunchesPerSecond, m_budget + (now - m_budgetAt) * kPunchesPerSecond / 1000.0), m_budgetAt = now;
        if (m_budget < 1.0)
            return false;
        m_budget -= 1.0, ++m_punches;
        return true;
    }

    void Meet::poll(Session &s, double now, const MeetCard &own)
    {
        if (m_state == Meeting::Off)
            return;
        if (m_started < 0)
            m_started = now, m_budgetAt = now;
        if (now - m_netsAt > 5000.0)
            m_netsAt = now, m_nets = m_setup.networks();
        std::deque<Work::Done> done;
        {
            std::lock_guard<std::mutex> lock(m_work->mutex);
            done.swap(m_work->done);
        }
        const bool seeks = m_host ? s.phase() == Phase::Hosting : m_accepted && s.open() && s.phase() == Phase::Joining;
        for (const Work::Done &d : done)
        {
            if (d.what == "keys")
            {
                m_keys = d.keys;
                continue;
            }
            if (d.what == "stun")
            {
                for (size_t i = 0; i < d.ips.size() && i < 2; ++i)
                    m_stun.push_back({{d.ips[i], static_cast<uint16_t>(kStunPort)}, {}, {}, 0, 0});
                if (m_stun.empty()) // no way to the internet now: later again
                    m_pace = now + 15000.0;
                continue;
            }
            m_requests += d.more;
            MeetAnswer a;
            const bool ok = d.answer.error == sa_https::Error::None && d.answer.status == 200;
            if (m_host)
            {
                if (!ok || !readAnswer(d.answer.body, kWaysDigits, a))
                {
                    failed(now);
                    continue;
                }
                m_fails = 0, m_state = Meeting::Open;
                m_next = now + 1000.0 * (own.players >= own.maxPlayers ? std::max(a.again, 30) : a.again);
                for (const std::string &box : a.boxes)
                {
                    MeetWays w;
                    if (!openWays(m_keys.guest, box, w) || w.session != m_session || !w.guest || m_peers.size() >= kMostPeers ||
                        std::find(m_met.begin(), m_met.end(), w.guest) != m_met.end())
                        continue;
                    if (m_met.size() >= 256)
                        m_met.erase(m_met.begin());
                    m_met.push_back(w.guest);
                    Peer p;
                    p.guest = w.guest, p.since = now;
                    const bool sameHome = !w.at.empty() && std::any_of(m_stun.begin(), m_stun.end(), [&w](const Stun &t) { return t.own.port && t.own.ip == w.at[0].ip; });
                    for (const Address &at : w.at)
                        if (reachable(at, sameHome))
                            p.at.push_back(at);
                    m_peers.push_back(std::move(p));
                }
                continue;
            }
            if (d.answer.error == sa_https::Error::None && d.answer.status == 404)
            {
                const bool had = m_session != 0; // its card was there: the host is in the other place, or has just gone
                m_fails = 0, m_session = 0;
                m_state = Meeting::NoGame, m_next = now + (++m_rounds < 12 ? 5000.0 : 15000.0);
                // the server may have been changed since, or only one of its computers was the old one
                if (m_work->old && !m_work->section.empty() && (had || ++m_nones % 4 == 0))
                    m_work->old = false, m_next = had ? now : m_next;
                continue;
            }
            const std::string first = d.answer.body.substr(0, d.answer.body.find('\n'));
            const auto says = [&first](const std::string &word) { return first.size() > word.size() && first.compare(first.size() - word.size(), word.size(), word) == 0; };
            const bool forWays = ok && (says(" seen") || says(" waiting")); // the answer to our box
            if (!ok || !readAnswer(d.answer.body, forWays ? kWaysDigits : kCardDigits, a) || a.boxes.size() != 1)
            {
                failed(now);
                continue;
            }
            if (!forWays)
            {
                uint64_t session = 0;
                if (!openCard(m_keys.card, a.boxes[0], m_card, session))
                {
                    failed(now);
                    continue;
                }
                m_fails = 0, m_session = session, m_rounds = 0;
                if (a.word == "old" && m_card.gameVersion == m_version)
                    m_work->old = true; // the host's game found a server without sections
                const bool other = m_card.gameVersion != m_version;
                m_state = other && !m_setup.game.empty() && !m_card.game.empty() && m_card.game != m_setup.game ? Meeting::OtherGame : other ? Meeting::OtherVersion : m_accepted ? Meeting::Waiting : Meeting::Found;
                m_next = m_accepted && !other ? now : now + 15000.0;
                m_seenAt = m_roundAt = 0;
                continue;
            }
            MeetWays w;
            if (!openWays(m_keys.host, a.boxes[0], w) || w.session != m_session)
            {
                m_session = 0, m_next = now + 3000.0; // the host has started anew
                continue;
            }
            m_fails = 0, m_peerChanging = w.changing;
            const bool sameHome = !w.at.empty() && std::any_of(m_stun.begin(), m_stun.end(), [&w](const Stun &t) { return t.own.port && t.own.ip == w.at[0].ip; });
            if (seeks)
                for (const Address &at : w.at)
                    if (reachable(at, sameHome))
                        s.addWay(at);
            if (a.word == "seen" && !m_seenAt)
                m_seenAt = now;
            if (m_state != Meeting::NoWay) // it stays until something else is known
                m_state = m_seenAt ? Meeting::Trying : Meeting::Waiting;
            m_next = now + (m_seenAt ? kRoundMs : 1000.0 * a.again);
        }
        if (m_keys.room.empty())
            return;
        if ((m_host || seeks) && m_stun.empty() && now >= m_pace)
        {
            for (const Address &a : m_setup.stun)
                m_stun.push_back({a, {}, {}, 0, 0});
            if (m_stun.empty())
                m_pace = now + 1e9, ask("stun", "");
            m_started = now;
        }
        if (m_host || seeks)
            stunPoll(s, now);
        m_host ? hostPoll(s, now, own) : guestPoll(s, now);
    }

    void Meet::hostPoll(Session &s, double now, const MeetCard &own)
    {
        const bool known = std::any_of(m_stun.begin(), m_stun.end(), [](const Stun &t) { return t.own.port != 0; });
        bool busy;
        {
            std::lock_guard<std::mutex> lock(m_work->mutex);
            busy = m_work->busy;
        }
        if (!busy && (known || now - m_started > kStunWaitMs))
        {
            const std::vector<Address> ways = ownWays(s);
            const bool changing = m_stun.size() > 1 && m_stun[0].own.port && m_stun[1].own.port && m_stun[0].own != m_stun[1].own;
            const bool otherWays = m_box.empty() || ways != m_sent || changing != m_sentChanging;
            if (now >= m_next || (otherWays && m_state == Meeting::Open))
            {
                if (otherWays)
                    m_sent = ways, m_sentChanging = changing, m_box = sealWays(m_keys.host, {m_session, 0, changing, ways});
                MeetCard c = own;
                c.gameVersion = m_version, c.game = m_setup.game, c.version = m_setup.version;
                if (m_cardBox.empty() || !sameCard(c, m_sentCard)) // the same boxes as long as nothing changes: the server has less to write
                    m_sentCard = c, m_cardBox = sealCard(m_keys.card, c, m_session);
                m_next = now + 60000.0;
                ask("host", "room=" + m_keys.room + "&card=" + m_cardBox + "&box=" + m_box);
            }
        }
        for (size_t i = 0; i < m_peers.size();)
        {
            Peer &p = m_peers[i];
            if (now - p.since > kPunchForMs || std::any_of(p.at.begin(), p.at.end(), [&s](const Address &a) { return s.playsFrom(a); }))
            {
                m_peers.erase(m_peers.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (now >= p.next)
            {
                p.next = now + (now - p.since < kPunchFastForMs ? kPunchMs : kPunchSlowMs);
                for (const Address &a : p.at)
                    if (mayPunch(now))
                        s.sendAside(a, punch(m_keys.punch), now);
            }
            ++i;
        }
    }

    void Meet::guestPoll(Session &s, double now)
    {
        if (m_accepted && s.phase() == Phase::Joined)
        {
            m_joined = true;
            return;
        }
        if (m_accepted && s.waitsForYes()) // there is a way: the host only has to say yes
        {
            m_state = Meeting::Trying, m_seenAt = now;
            return;
        }
        if (m_joined) // the host is lost: from the start, the player has said yes before
            m_joined = false, m_session = 0, m_next = now, m_seenAt = m_roundAt = 0;
        bool busy;
        {
            std::lock_guard<std::mutex> lock(m_work->mutex);
            busy = m_work->busy;
        }
        if (m_seenAt && (now - m_seenAt > kNoWayMs || (m_peerChanging && m_stun.size() > 1 && m_stun[0].own.port && m_stun[1].own.port && m_stun[0].own != m_stun[1].own && now - m_seenAt > kNoWaySureMs)))
            m_state = Meeting::NoWay;
        if (busy || m_state == Meeting::OtherVersion || m_state == Meeting::OtherGame)
            return;
        if (!m_session)
        {
            if (now >= m_next)
                m_next = now + 60000.0, ask("join", "room=" + m_keys.room);
            return;
        }
        if (!m_accepted)
        {
            if (now >= m_next && now - m_started < 600000.0) // the page may stand open for long
                m_next = now + 60000.0, ask("join", "room=" + m_keys.room);
            return;
        }
        if (!s.open() || s.phase() != Phase::Joining)
            return;
        const bool known = std::any_of(m_stun.begin(), m_stun.end(), [](const Stun &t) { return t.own.port != 0; });
        if (!known && now - m_started < kStunWaitMs)
            return;
        if (m_state == Meeting::Found)
            m_state = Meeting::Waiting, m_next = now;
        if (now < m_next)
            return;
        if (!m_roundAt || now - m_roundAt >= kRoundMs) // a new box is a new message: the host's game tries again
        {
            const bool changing = m_stun.size() > 1 && m_stun[0].own.port && m_stun[1].own.port && m_stun[0].own != m_stun[1].own;
            m_roundAt = now, m_guest = randomNumber(), m_seenAt = 0;
            m_box = sealWays(m_keys.guest, {m_session, m_guest, changing, ownWays(s)});
        }
        uint8_t id[8];
        std::memcpy(id, &m_guest, 8);
        m_next = now + 60000.0;
        ask("join", "room=" + m_keys.room + "&guest=" + hexDigits(id, 8) + "&box=" + m_box);
    }
}
