# The meeting point

Two homes cannot find each other by themselves: a router lets nobody in who was not called first. This very small server tells two games where the other one
is, so that a friend only types a join code. Then they talk to each other directly. Nobody plays *through* it, and without it everything else
works: the same Wi-Fi, invites, addresses, Tailscale.

**You only want to play?** Read [MULTIPLAYER.md](../../docs/MULTIPLAYER.md#join-with-the-code-alone). This page is for who wants to check what the server does, or run one.

| File | What |
|---|---|
| `rooms.mjs` | everything it does, about 220 lines |
| `worker.mjs`, `wrangler.toml` | runs it on Cloudflare |
| `node.mjs`, `test.mjs` | runs it on this computer, for the tests: `node test.mjs` |

No packages, no build step. The licence is the project's, [GPL-3.0](../../LICENSE).

## In short

| | |
|---|---|
| **It sees** | the internet address a request comes from, as every web server does; a room number made from the join code; sealed boxes of a fixed size; when they come; **which game you play**, out of four ([sections](#a-section-for-each-game)) |
| **It does not see** | the join code, a name, what is in the boxes, a player's key, anything that happens in the game |
| **It stores** | a room (its number, two boxes of the host, one for each guest) for 150 seconds after the host's last sign of life, a guest's box for 30. What is over leaves the disk within a few minutes. Besides the rooms only totals for each day ([below](#how-much-it-is-used)) |
| **It does not store** | addresses (it counts requests by them in its memory, for a minute), logs |
| **Limits** | 90 requests a minute for one address; for each game 1500 a minute and 2000 rooms; 600 bytes a request, 8 waiting guests a room |

How a join goes:

1. The host's game asks a STUN server (`stun.cloudflare.com`) what its own internet address is. It makes a room number and keys from the join code, and leaves two boxes here: a *card* (its name, how
   many play) and its addresses.
2. The friend's game makes the same number from the same code, fetches the card, and asks its player. So far the host has learned nothing.
3. After the yes it leaves its own addresses and gets the host's. Both send small packets to each other until one gets through. Then the game's own encrypted connection starts, with its own check of the code.

### A section for each game

GTA San Andreas, Bully, GTA Liberty City Stories and GTA Vice City Stories use the same server and the same address. Each has a section of its own, with its own rooms, limits and totals, so a rush in one
does not fill the rooms of another. For that a request names the game (`/v2/bully/host`): **so the server learns which game somebody plays**, together with the internet address it sees anyway. It keeps the two nowhere together.
Games that are not on the list are refused.

- San Andreas up to 0.1.2 does not name its game (`/v1/host`). Those requests have the *old* section and work as they always did.
- **A code of another game:** when a room is not in the section that was asked, the server looks for it in the others, for one room at most once a minute, and hands over its *card*, nothing else. So the friend reads that the code is
  for another game or another version. The hosts' and guests' addresses never leave their section.

**No promises.** It is a free hobby service without any guarantee: it can be slow, full or switched off at any time. Nobody here knows, checks or moderates who plays with whom. You play with others at your own risk,
so only with people you trust.

The requests are at the top of `rooms.mjs`; the game's side is [`src/net/meet.cpp`](../../src/net/meet.cpp).

## How much it is used

`/stats` after the server's address shows it to everybody, one line for each day (UTC) since the beginning, the newest first, and the sum:

```
day(UTC) games guests most_games_at_once
2026-12-17 12 9 4
2026-12-16 5 3 2
total 17 12 4
```

These first lines are the old section: games that do not say which one they are, San Andreas up to 0.1.2 and test builds. They stay as they always were and get fewer as players update. Below them the
same table follows for each game, under its name.

To keep a copy: `curl https://your-server.example/stats > stats.txt`.

Totals only: no address, no room, nothing that tells one player from another. So the numbers are rough. A game counts again after *New code*, or when it was silent for more than two minutes. *Guests* are those who asked
to come in, whether it worked or not; whoever comes within a minute of the last one, to the same game, counts as the same, and who comes back later counts again. Games in one home network, by address or by
a VPN do not come here at all. Anybody can make the numbers larger than they are.

## Use another server

The game asks only the address it was built with, `kMeetAddress` in [`meet_address.h`](../../src/net/meet_address.h). For your own server, put a line into
[`env.txt`](../../docs/ENV_OVERRIDES.md) on every player's device: `SA_NET_MEET=https://your-server.example`. `SA_NET_MEET=0` switches it off. Both players need the same one.

## Run your own (free)

**Before you start.** The address is public, and everybody who plays sees it. Nothing in these files, in the answers or in the error pages names you, so keep it that way:

- Your `workers.dev` name is part of the address. Cloudflare may suggest one made from your e-mail address. Pick a neutral one, such as `quiet-harbor`. It can be changed
  later (Workers & Pages > your subdomain), but the old address stops working then.
- An own domain is fine too, if its registration is private (Cloudflare's registrar hides your details by itself).
- Switch on two-factor login: Cloudflare's page > My Profile > Authentication. Who has the account has the server.
- Stay on the free plan. It has no bill: when its share for the day is used up, requests fail until the next day.

You need a Cloudflare account (free, no card) and [Node](https://nodejs.org) 20 or newer. In a terminal, in this folder (`server/meeting`):

1. `npx wrangler login`
   The first time it asks to install `wrangler`, Cloudflare's own tool: press Enter. A browser page opens; press **Allow**. The terminal says
   *Successfully logged in*.
2. `npx wrangler deploy`
   The first time it may ask for your `workers.dev` name (see above). At the end it prints the address:

   ```
   https://sa-meeting.quiet-harbor.workers.dev
   ```
3. Check it (a new address can take a few minutes): `curl https://sa-meeting.quiet-harbor.workers.dev/` answers `meeting point: ok`.

If step 2 complains about `ratelimits`, your plan does not have them: delete that block from `wrangler.toml` and try again. The limits in the code stay.

**Give the address to the game**, as above. To build it in for everybody: the line `kMeetAddress`, and the server's name in the list of [PRIVACY.md](../../docs/PRIVACY.md), which a check compares.

| To | Do |
|---|---|
| change it | edit, `node test.mjs`, `npx wrangler deploy` again. Games that run meanwhile notice nothing: the rooms are on the disk |
| go back to the version before | `npx wrangler rollback`, and say yes to its questions. The totals stay |
| switch it off for a while | Cloudflare's page > Workers & Pages > sa-meeting > Settings > Domains & Routes > `workers.dev`: Disable |
| delete it and all it stores | `npx wrangler delete` |
| see how much it is used | Cloudflare's page > Workers & Pages > sa-meeting > Metrics. Numbers only, no addresses |

`workers.dev` addresses are blocked in some networks and countries. An own domain that is at Cloudflare is steadier: put
`routes = [{ pattern = "meet.example.com", custom_domain = true }]` into `wrangler.toml`, above `[observability]`, and deploy again.

## Attacks

**Your home is not involved.** The server runs at Cloudflare; nobody learns the operator's address from it, and Cloudflare stops floods of the raw kind (many gigabits) by itself.

**What can happen: the day's share is used up.** The free plan has 100,000 requests a day for the Worker and as many for its Durable Objects, all sections together: they share it. One computer that
asks a hundred times a second uses that up in a quarter of an hour, and *refused requests count too*. Then the server is silent until 00:00 UTC. It costs nothing, nothing is lost, and the
game goes on quietly: hosts stay open at home and by address, and a guest reads that the meeting point does not answer. There is no complete protection against this on a
`workers.dev` address.

- What the code does: it refuses at once what has the wrong method, length or form; then Cloudflare's own counter refuses an address that asks more than 90 times a minute, before the Durable Object is
  asked; the object counts again for all together. A look into the other sections asks four objects more, so it takes four more of the asker's 90, and there are at most 20 looks a minute. So an attacker wastes the Worker's share, but not the object's, its disk or its time.
- What helps more, with an own domain: Cloudflare's firewall works *before* the Worker, and what it stops does not count. Cloudflare's page > your domain >
  Security > Security rules > Rate limiting rule (the free plan has one): path starts with `/v`, more than 20 requests in 10 seconds from one address, block for 10 seconds. Then
  disable the `workers.dev` address, or it stays a way around. *Not tried yet.*
- If somebody keeps at it: disable the address for a day. Nobody needs the server to play.

**What the share carries without an attack.** A host asks every 5 seconds in the first three minutes and while a friend is joining, then every 30 seconds, about 270 times in two hours; a
joining friend asks about 3 to 10 times. That is some 350 evenings of two hours a day.

## Why it can be trusted with little

- **Not the join code.** The room's number and the keys of the boxes are made from the code with a slow hash (PBKDF2, 200,000 rounds, then HMAC). Whoever
  has the number could try out codes. The usual code of eight letters would be found that way: 31^8 codes, one fast graphics card does some 40,000 a second, so about
  four months on average, or a day with a hundred cards. So a game that is open to friends on the internet has a code of **twelve** letters: a million times more, hundreds of
  thousands of years for the same card. Shorter codes are never used here.
- **Not what the games tell each other.** Names and addresses lie in sealed boxes of a fixed size. It does see the address each request comes from, as every web server does; it
  counts requests by it for a minute in its memory and stores it nowhere. It sees which game asks. Cloudflare sees both too.
- **It cannot aim the games at somebody.** A game sends only to addresses out of a box that was sealed with the code, and a guest's box counts only for the
  one session it was made for, so an old one cannot be used again. Addresses no player can have (reserved, broadcast, ports below 1024) are dropped, and a host sends at
  most 40 small datagrams a second, for 30 seconds a guest.
- A room is forgotten 150 seconds after the host's last sign of life, or at once when the game ends; a guest's box after 30 seconds. Both leave the disk within
  a few minutes. Nothing is logged.
- What it can still do: be silent, or see that two network addresses asked for the same room.

## A relay, later

Two things need one: networks that both hide their players behind changing ports (many mobile providers, offices) cannot be joined directly, and only a relay
keeps the players' addresses from each other. Cloudflare sells one, TURN:

- **Server:** a TURN key made on Cloudflare's page, kept with `npx wrangler secret put`; a new request that gives a host and an admitted guest short-lived names for `turn.cloudflare.com`, some
  minutes long and limited for each room.
- **Game:** a TURN client on the same socket (Allocate, CreatePermission, ChannelBind, a refresh every few minutes). Its address goes into the sealed box as one more way, asked last. For a game with
  strangers it is the *only* way in the box, and the game takes part in nothing else: no STUN, no direct address. What the games say stays encrypted between them.
- **Cost:** 0.05 US dollars for each GB that leaves Cloudflare (December 2026). A host of four sends up to 1.2 Mbit/s, about 0.5 GB an hour, its guests less: some 3 to 5 cents an hour for a full
  game of four, 15 to 20 for eight. It needs a payment method, so a flood could cost money: a limit for each room and for the day in the Worker, and a notice by mail
  from Cloudflare, come first.

## Found a weakness?

Please say so. Write an issue that names the part (the server, the sealed boxes, the packets between the games) and what somebody could do with it, **without** the steps or a program that does it, and ask for
a private way to send the rest. Never with other people's addresses or join codes in it. Try things on your own server, not on one that others play with.
