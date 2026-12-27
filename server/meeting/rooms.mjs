// The meeting point's whole logic (README.md), the same on Cloudflare (worker.mjs) and on any computer with Node (node.mjs).
//
// Two games that cannot find each other leave sealed boxes here: the host a card (its name, how many play) and one with its addresses,
// each guest one with its own addresses. A guest gets the card first, the host's addresses only for its own. The boxes are encrypted with a key made from the join code, which this server never gets. It sees: a room number made from the code
// with a slow hash, the size of the boxes (always the same), and the address a request comes from, like every web server.
// No names, no accounts, no log. A room is forgotten kRoomMs after its host's last sign of life, a guest's box after kGuestMs.
//
//   POST /v1/host   room=R&card=C&box=B   opens or renews a room   ok SECONDS / one line for each guest's new box
//   POST /v1/join   room=R                asks what game it is     ok SECONDS / card         none: no such room
//   POST /v1/join   room=R&guest=G&box=B  wants in                 ok SECONDS seen|waiting / the host's box
//   POST /v1/gone   room=R                the host has ended       ok
//   GET  /stats                           how much it is used      one line a day: plain totals, for everybody to read
// SECONDS: when to ask again. Everything is lower case hex: R 32 digits, G 16, C kCardDigits, B kBoxDigits.
//
// /v2/sa/, /v2/bully/, /v2/lcs/ and /v2/vcs/ take the same three requests, each for one game: a section with rooms, limits and totals of its own.
// /v1/ is the section of the games that do not say which one they are (San Andreas up to 0.1.2); it stays as it was. Who asks what game it is
// and is in the wrong section gets the card from the other one, never more than the card. /v2/ says where it was: "ok SECONDS SECTION",
// SECTION is one of kSections, or "old" for /v1/. A server or a game this page does not know is a 400, "bad".

export const kBoxDigits = 272, kCardDigits = 176;
export const kMostBytes = 600;
export const kRoomMs = 150_000, kGuestMs = 30_000;
const kMostRooms = 2000, kMostGuests = 8;
export const kStatsMs = 60_000; // an answer to /stats is used again that long
const kSameGuestMs = 60_000;
const kPerAddress = 90, kTogether = 1500; // requests a minute
const kBusyMs = 3 * 60_000, kOftenS = 5, kSeldomS = 30; // a host asks often while friends are likely to come; a room outlives a lost renewal

// the games by their section's name: a fixed list, so that nobody can open sections of his own
export const kSections = new Map([["sa", "GTA San Andreas"], ["bully", "Bully"], ["lcs", "GTA Liberty City Stories"], ["vcs", "GTA Vice City Stories"]]);
export const kOld = "all"; // the section of /v1/, under the name it always had: its rooms and totals are kept by it

const kLookAgainMs = 60_000, kLooks = 20, kLooksKept = 1000; // a look asks every other section: for one room once a minute, together kLooks a minute

const kForm = new RegExp(`^room=([0-9a-f]{32})(?:(?:&guest=([0-9a-f]{16})|&card=([0-9a-f]{${kCardDigits}}))&box=([0-9a-f]{${kBoxDigits}}))?$`);

// { section, path } of a request, the path without its section; null: none this server knows
export function sectionOf(path) {
  const m = /^\/(?:v1|v2\/([a-z]{1,8}))\/(host|join|gone)$/.exec(path);
  if (!m || (m[1] && !kSections.has(m[1]))) return null;
  return { section: m[1] ?? kOld, path: "/v1/" + m[2] };
}

// { what, room, ... } or null: not a request this server knows
export function parse(path, body) {
  const m = body.length <= kMostBytes && kForm.exec(body);
  if (!m) return null;
  const [, room, guest, card, box] = m;
  if (path === "/v1/host" && card) return { what: "host", room, card, box };
  if (path === "/v1/join" && !card) return { what: "join", room, guest, box };
  if (path === "/v1/gone" && !box) return { what: "gone", room };
  return null;
}

// who asks, for the limit: an IPv4 address, or the first half of an IPv6 one (one home has all of that)
export function askerOf(address) {
  return address.includes(":") && !address.includes(".") ? address.split(":").slice(0, 4).join(":") : address;
}

// When to look for a room in the other sections: the memory of one process, nothing depends on it but how often
export class Looks {
  #at = new Map();
  #minute = 0;
  #count = 0;

  may(section, room, now) {
    const minute = Math.floor(now / 60_000), key = section + room;
    if (minute !== this.#minute) (this.#minute = minute), (this.#count = 0);
    if (this.#count >= kLooks || now - this.#at.get(key) < kLookAgainMs) return false;
    if (this.#at.size >= kLooksKept) this.#at.clear();
    this.#at.set(key, now), ++this.#count;
    return true;
  }
}

// One request, whichever section it is for. `go(section, ask)` asks that section's Rooms: [HTTP status, text]. `may()`: the asker's share allows a look
export async function serve(section, ask, go, may) {
  const own = await go(section, ask);
  if (own[0] !== 404 || ask.what !== "join" || ask.guest || !(await may())) return own;
  const others = [kOld, ...kSections.keys()].filter((s) => s !== section);
  // one that does not answer is as if it had nothing: the own section's "none" is an answer all the same
  const found = await Promise.all(others.map((s) => go(s, ask).catch(() => [503, ""])));
  const at = found.findIndex(([status]) => status === 200);
  if (at < 0) return own;
  const [first, card] = found[at][1].split("\n");
  const where = others[at] === kOld ? "old" : others[at];
  return [200, `${first}${section === kOld ? "" : " " + where}\n${card}\n`]; // an old game reads no word there
}

// The old lines first and as they always were, so that what reads them goes on; then each game. `of(section)`: its Rooms' stats()
export async function allStats(of) {
  const [old, ...games] = await Promise.all([kOld, ...kSections.keys()].map(of));
  const names = [...kSections.values()];
  return `${old}\nThe lines above count the games that do not say which one they are: GTA San Andreas up to 0.1.2, and test builds. The others, each for itself:\n` +
    games.map((text, i) => `\n${names[i]}\n${text}`).join("");
}

export class Rooms {
  // room -> { since, until, card, box, guests: { G: { until, box, seen } } }. `changed`: the rooms to write to a disk, if there is one
  rooms = new Map();
  changed = new Set();
  // "2026-12-17" (UTC) -> { games, guests, most }: totals, nothing about anybody. `countedAnew`: the days to write to a disk
  days = new Map();
  countedAnew = new Set();
  #asked = new Map();
  #minute = 0;
  #perAddress;

  constructor(perAddress = kPerAddress) {
    this.#perAddress = perAddress;
  }

  #tooMany(from, now) {
    const minute = Math.floor(now / 60_000);
    if (minute !== this.#minute) (this.#minute = minute), this.#asked.clear();
    const one = (this.#asked.get(from) ?? 0) + 1, all = (this.#asked.get("") ?? 0) + 1;
    if (one > this.#perAddress || all > kTogether) return true; // not counted: one address alone cannot use up what all have together
    this.#asked.set(from, one), this.#asked.set("", all);
    return false;
  }

  #count(now, what) {
    const name = new Date(now).toISOString().slice(0, 10);
    let day = this.days.get(name);
    if (!day) this.days.set(name, (day = { games: 0, guests: 0, most: 0 })); // every day stays: some ten thousand numbers in ten years
    if (what) ++day[what];
    let open = 0;
    if (what !== "guests") for (const room of this.rooms.values()) open += room.until > now;
    if (!what && open <= day.most) return;
    day.most = Math.max(day.most, open);
    this.countedAnew.add(name);
  }

  // the newest day first, all of them, then everything together
  stats() {
    const lines = [...this.days].sort().reverse().map(([name, d]) => `${name} ${d.games} ${d.guests} ${d.most}`);
    const all = { games: 0, guests: 0, most: 0 };
    for (const d of this.days.values()) (all.games += d.games), (all.guests += d.guests), (all.most = Math.max(all.most, d.most));
    return ["day(UTC) games guests most_games_at_once", ...lines, `total ${all.games} ${all.guests} ${all.most}`].join("\n") + "\n";
  }

  // forgets what is over; true: something is left
  tidy(now) {
    for (const [name, room] of this.rooms) if (room.until <= now) this.rooms.delete(name), this.changed.add(name);
    if (this.rooms.size) this.#count(now); // a game that runs past midnight is one of the new day's "at once"
    return this.rooms.size > 0;
  }

  // `ask` from parse(); [HTTP status, text]
  answer(ask, from, now) {
    if (this.#tooMany(from, now)) return [429, "busy\n"];
    let room = this.rooms.get(ask.room);
    if (room && room.until <= now) this.rooms.delete(ask.room), this.changed.add(ask.room), (room = undefined);
    if (ask.what === "gone") {
      if (this.rooms.delete(ask.room)) this.changed.add(ask.room);
      return [200, "ok\n"];
    }
    if (ask.what === "host") {
      const opens = !room;
      if (opens) {
        if (this.rooms.size >= kMostRooms) this.tidy(now);
        if (this.rooms.size >= kMostRooms) return [429, "busy\n"];
        this.rooms.set(ask.room, (room = { since: now, until: 0, card: "", box: "", guests: {} }));
      }
      let write = room.box !== ask.box || room.card !== ask.card || room.until - now < kRoomMs / 2; // not every renewal is written to the disk
      (room.card = ask.card), (room.box = ask.box);
      if (write) room.until = now + kRoomMs;
      if (opens) this.#count(now, "games");
      const boxes = [];
      let guests = 0;
      for (const [name, g] of Object.entries(room.guests)) {
        if (g.until <= now) { delete room.guests[name]; write = true; continue; }
        ++guests;
        if (!g.seen) boxes.push(g.box), (g.seen = write = true);
      }
      if (write) this.changed.add(ask.room);
      const often = guests > 0 || now - room.since < kBusyMs;
      return [200, [`ok ${often ? kOftenS : kSeldomS}`, ...boxes].join("\n") + "\n"];
    }
    if (!room) return [404, "none\n"];
    if (!ask.guest) return [200, `ok ${kOftenS}\n${room.card}\n`];
    const before = room.guests[ask.guest];
    if (!before || before.until <= now) {
      for (const [name, g] of Object.entries(room.guests)) if (g.until <= now) delete room.guests[name];
      if (Object.keys(room.guests).length >= kMostGuests) return [429, "busy\n"];
    }
    // Who tries again has a new number, and nothing here can tell two guests apart: who comes within a minute of the last one counts as the same
    if (!before) {
      if (!(now - room.tried < kSameGuestMs)) this.#count(now, "guests");
      room.tried = now;
    }
    const seen = before?.seen && before.box === ask.box; // the host has had it
    room.guests[ask.guest] = { until: now + kGuestMs, box: ask.box, seen: !!seen };
    this.changed.add(ask.room);
    return [200, `ok ${kOftenS} ${seen ? "seen" : "waiting"}\n${room.box}\n`];
  }
}
