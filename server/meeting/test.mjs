// `node test.mjs`: the server's own checks, no network needed beyond this computer. The rooms with a made-up clock, the Worker with a
// stand-in for Cloudflare's Durable Objects (they sleep and wake), and node.mjs as a real server.
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { fileURLToPath } from "node:url";
import { Rooms, Looks, parse, sectionOf, serve, allStats, askerOf, kSections, kOld, kBoxDigits, kCardDigits, kRoomMs, kGuestMs } from "./rooms.mjs";
import worker, { Meeting } from "./worker.mjs";

const R = "0".repeat(31) + "1", G = "a".repeat(16), B = "b".repeat(kBoxDigits), C = "c".repeat(kBoxDigits), D = "d".repeat(kCardDigits);
const host = (room = R, box = B) => ({ what: "host", room, card: D, box }), join = (guest, box, room = R) => ({ what: "join", room, guest, box });
let checks = 0;
const check = async (name, what) => { await what(); ++checks; console.log("ok   " + name); };

await check("only the exact form is read", () => {
  assert.deepEqual(parse("/v1/host", `room=${R}&card=${D}&box=${B}`), host());
  assert.deepEqual(parse("/v1/join", `room=${R}&guest=${G}&box=${B}`), join(G, B));
  assert.ok(parse("/v1/join", `room=${R}`) && parse("/v1/gone", `room=${R}`));
  for (const [path, body] of [["/v1/host", `room=${R}`], ["/v1/host", `room=${R}&guest=${G}&box=${B}`], ["/v1/join", `room=${R}&card=${D}&box=${B}`], ["/v1/join", `room=${R}&box=${B}`], ["/v1/host", `room=${R}&box=${B}`],
    ["/v1/gone", `room=${R}&card=${D}&box=${B}`], ["/v1/other", `room=${R}`], ["/v1/join", `room=${R.toUpperCase()}x`], ["/v1/join", `room=${R}\n`],
    ["/v1/join", `room=${R}&room=${R}`], ["/v1/host", `room=${R}&card=${D}&box=${B}0`], ["/v1/host", `room=${R}&box=${B.slice(1)}`], ["/v1/join", ""],
    ["/v1/join", "x".repeat(5000)], ["/v1/join", `room=__proto__`]]) assert.equal(parse(path, body), null, path + " " + body.slice(0, 60));
});

await check("a guest gets the host's box, the host each guest's once", () => {
  const r = new Rooms();
  assert.deepEqual(r.answer(join(), "1", 0), [404, "none\n"]);
  assert.deepEqual(r.answer(host(), "1", 0), [200, "ok 5\n"]);
  assert.deepEqual(r.answer(join(), "2", 1), [200, `ok 5\n${D}\n`]);
  assert.deepEqual(r.answer(join(G, C), "2", 2), [200, `ok 5 waiting\n${B}\n`]);
  assert.deepEqual(r.answer(host(), "1", 3), [200, `ok 5\n${C}\n`]);
  assert.deepEqual(r.answer(host(), "1", 4), [200, "ok 5\n"]);
  assert.deepEqual(r.answer(join(G, C), "2", 5), [200, `ok 5 seen\n${B}\n`]);
  assert.deepEqual(r.answer(join(G, B), "2", 6), [200, `ok 5 waiting\n${B}\n`], "a new box is a new message");
  assert.deepEqual(r.answer({ what: "gone", room: R }, "1", 7), [200, "ok\n"]);
  assert.deepEqual(r.answer(join(), "2", 8), [404, "none\n"]);
});

await check("rooms and boxes run out", () => {
  const r = new Rooms();
  r.answer(host(), "1", 0), r.answer(join(G, C), "2", 0);
  assert.deepEqual(r.answer(host(), "1", kGuestMs + 1), [200, "ok 5\n"], "the guest's box is too old");
  assert.equal(r.answer(join(), "2", kRoomMs + 1)[0], 404);
  r.answer(host(), "1", 10 * 60_000), r.tidy(13 * 60_000);
  assert.equal(r.rooms.size, 0);
  for (let t = 0; t <= 3600; t += 30) assert.equal(r.answer(host(), "1", 1e9 + t * 1000)[0], 200);
  assert.equal(r.answer(join(), "2", 1e9 + 3601_000)[0], 200, "a host that renews stays");
  assert.match(r.answer(host(), "1", 1e9 + 3602_000)[1], /^ok 30/, "a quiet room asks seldom");
});

await check("floods end at the limits", () => {
  let r = new Rooms(), ok = 0;
  for (let i = 0; i < 1000; ++i) ok += r.answer(join(), "1", 0)[0] !== 429;
  assert.equal(ok, 90);
  assert.equal(r.answer(join(), "2", 0)[0], 404, "another address is not held up");
  for (let i = 0; i < 5000; ++i) r.answer(join(), "1", 0);
  assert.equal(r.answer(join(), "3", 0)[0], 404, "what one address asks too much does not use up the others' share");
  assert.equal(r.answer(join(), "1", 60_000)[0], 404, "a minute later it goes on");
  r = new Rooms(), ok = 0;
  for (let i = 0; i < 5000; ++i) ok += r.answer(join(), "ip" + i, 0)[0] !== 429;
  assert.equal(ok, 1500);
  r = new Rooms();
  for (let i = 0; i < 2500; ++i) r.answer(host(i.toString(16).padStart(32, "0")), "ip" + i, (i / 1000 | 0) * 60_000 % 80_000);
  assert.ok(r.rooms.size <= 2000);
  r = new Rooms(), r.answer(host(), "1", 0), ok = 0;
  for (let i = 0; i < 50; ++i) ok += r.answer(join(i.toString(16).padStart(16, "0"), C), "g" + i, 0)[0] === 200;
  assert.equal(ok, 8);
  assert.equal(askerOf("2001:db8:1:2:3:4:5:6"), askerOf("2001:db8:1:2:ffff::1"));
  assert.equal(askerOf("::ffff:1.2.3.4"), "::ffff:1.2.3.4");
});

await check("totals for a day: new games, guests, the most at once", () => {
  const r = new Rooms(), day = 86_400_000, t = 20_000 * day, name = (n) => n.toString(16).padStart(32, "0"), guest = (n) => n.toString(16).padStart(16, "0");
  const today = () => r.stats().split("\n")[1];
  r.answer(join(), "9", t), assert.equal(r.days.size, 0, "a look at a room that is not there counts nothing");
  r.answer(host(), "1", t), r.answer(host(R, C), "1", t + 1000), r.answer(host(), "1", t + 60_000);
  assert.equal(today(), "2024-10-04 1 0 1", "a renewal and a new box are the same game");
  r.answer(join(), "2", t + 60_000), assert.equal(today(), "2024-10-04 1 0 1", "who only looks is no guest");
  r.answer(join(guest(1), C), "2", t + 60_000), r.answer(join(guest(1), C), "2", t + 65_000);
  for (let i = 2; i < 6; ++i) r.answer(host(), "1", t + 60_000 + i * 25_000), r.answer(join(guest(i), C), "2", t + 60_000 + i * 25_000);
  assert.equal(today(), "2024-10-04 1 1 1", "one who tries for minutes counts once");
  r.answer(host(), "1", t + 220_000), r.answer(host(), "1", t + 250_000), r.answer(join(guest(9), C), "3", t + 260_000), assert.equal(today(), "2024-10-04 1 2 1");
  r.answer(host(name(7)), "4", t + 260_000), assert.equal(today(), "2024-10-04 2 2 2");
  r.answer({ what: "gone", room: name(7) }, "4", t + 261_000), r.answer(host(name(8)), "4", t + 262_000), assert.equal(today(), "2024-10-04 3 2 2", "one after the other is not at once");
  r.answer(host(name(8)), "4", t + day - 1000), r.tidy(t + day + 1000), assert.equal(today(), "2024-10-05 0 0 1", "past midnight: a game of both days, opened on the first");
  for (let i = 2; i < 200; ++i) r.answer(host(), "1", t + i * day), r.tidy(t + i * day + 100_000);
  assert.equal(r.days.size, 200), assert.match(r.stats(), /\n2024-10-04 \d+ 2 \d+\n/, "every day is kept");
  assert.match(r.stats(), /^day\(UTC\) games guests most_games_at_once\n(\d{4}-\d\d-\d\d \d+ \d+ \d+\n){200}total \d+ \d+ \d+\n$/, "numbers and nothing else");
});

await check("the Worker, also when its object sleeps in between", async () => {
  const cells = new Map(); // one for each section: { disk, alarm, object }
  let writes = 0, asked = 0, broken = "";
  const cell = (n) => cells.get(n) ?? cells.set(n, { disk: new Map(), alarm: null, object: null }).get(n);
  const wake = async (c) => {
    let ready;
    c.object = new Meeting({
      storage: {
        list: async () => structuredClone(c.disk), getAlarm: async () => c.alarm, setAlarm: async (t) => { c.alarm = t; },
        put: async (k, v) => { ++writes, c.disk.set(k, structuredClone(v)); }, delete: async (k) => c.disk.delete(k),
      },
      blockConcurrencyWhile: (f) => (ready = f()),
    });
    await ready;
  };
  const sleep = () => cells.forEach((c) => (c.object = null));
  const env = { MEETING: { idFromName: (n) => n, get: (n) => ({ fetch: async (u, o) => {
    if (++asked, n === broken) throw new Error("not there");
    if (!cell(n).object) await wake(cell(n));
    return cell(n).object.fetch(new Request(u, o));
  } }) } };
  const all = cell(kOld);
  const ask = async (path, body, more = {}) => {
    const a = await worker.fetch(new Request("https://x.example" + path, { method: "POST", body, headers: { "content-length": String(body.length), "cf-connecting-ip": "192.0.2.1", ...more } }), env);
    return [a.status, await a.text()];
  };
  assert.deepEqual(await ask("/v1/host", `room=${R}&card=${D}&box=${B}`), [200, "ok 5\n"]);
  sleep();
  assert.deepEqual(await ask("/v1/join", `room=${R}&guest=${G}&box=${C}`), [200, `ok 5 waiting\n${B}\n`]);
  sleep();
  assert.deepEqual(await ask("/v1/host", `room=${R}&card=${D}&box=${B}`), [200, `ok 5\n${C}\n`]);
  sleep();
  assert.deepEqual(await ask("/v1/join", `room=${R}&guest=${G}&box=${C}`), [200, `ok 5 seen\n${B}\n`]);
  const before = asked;
  assert.equal((await ask("/v1/host", "room=1"))[0], 400);
  assert.equal((await ask("/v1/host", `room=${R}&card=${D}&box=${B}`, { "content-length": "999999" }))[0], 400);
  assert.equal((await worker.fetch(new Request("https://x.example/v1/host"), env)).status, 400);
  assert.equal(await (await worker.fetch(new Request("https://x.example/"), env)).text(), "meeting point: ok\n");
  assert.equal(asked, before, "what is malformed does not reach the object");
  assert.ok(all.alarm > 0 && writes < 8);
  const stats = async (from = "192.0.2.7") => worker.fetch(new Request("https://x.example/stats", { headers: { "cf-connecting-ip": from } }), env);
  sleep();
  const first = await stats(), reached = asked;
  assert.match(await first.text(), /^day\(UTC\) .*\n\d{4}-\d\d-\d\d 1 1 1\ntotal 1 1 1\n\n/, "the totals survive the sleep");
  for (let i = 0; i < 50; ++i) assert.equal((await stats()).status, 200);
  assert.equal(asked, reached, "fifty more questions in the same minute do not reach the objects");
  assert.equal((await worker.fetch(new Request("https://x.example/stats", { method: "POST", body: "x" }), env)).status, 400);
  env.PER_ADDRESS = { limit: async ({ key }) => ({ success: key !== "192.0.2.1" }) };
  assert.equal((await ask("/v1/join", `room=${R}`))[0], 429);
  assert.equal(asked, reached, "Cloudflare's counter comes first");
  all.disk.get(R).until = 0, await wake(all), await all.object.alarm();
  assert.deepEqual([...all.disk.keys()].map((k) => k.slice(0, 4)), ["day:"], "the alarm clears the disk, only the day's totals stay");
  writes = 0, sleep(), env.PER_ADDRESS = undefined;
  for (let i = 0; i < 80; ++i) await ask("/v1/host", `room=${i.toString(16).padStart(32, "e")}&card=${D}&box=${B}`);
  assert.ok(writes <= 82, "a flood of new rooms: the totals are written once, not each time");
  await all.object.alarm(), assert.ok(all.disk.size > 80);

  // the sections: an object each, the same code from two games is two rooms
  const S = "5".repeat(32), other = { "cf-connecting-ip": "192.0.2.50" };
  const form = (room, box) => `room=${room}&card=${D}&box=${box}`;
  assert.deepEqual(await ask("/v2/bully/host", form(S, B), other), [200, "ok 5\n"]);
  assert.deepEqual([...cells.keys()].filter((n) => cell(n).disk.has(S)), ["bully"]);
  sleep();
  assert.deepEqual(await ask("/v2/bully/join", `room=${S}&guest=${G}&box=${C}`, other), [200, `ok 5 waiting\n${B}\n`]);
  assert.deepEqual(await ask("/v2/sa/join", `room=${S}&guest=${G}&box=${C}`, other), [404, "none\n"], "the addresses only in its own section");
  broken = "vcs";
  assert.deepEqual(await ask("/v2/sa/join", `room=${S}`, other), [200, `ok 5 bully\n${D}\n`], "the wrong game: the card and where it was, though one section is out of order");
  broken = "sa";
  assert.deepEqual(await ask("/v2/sa/join", `room=${S}`, other), [503, "busy\n"]);
  broken = "";
  assert.deepEqual(await ask("/v1/join", `room=${S}`, other), [200, `ok 5\n${D}\n`], "an old game: the card as it knows it");
  let now = asked;
  for (const path of ["/v2/gta/host", "/v2/all/host", "/v2/old/host", "/v2/constructor/host", "/v2/__proto__/host", "/v2//host", "/v2/host", "/v2/SA/host", "/v2/sa/host/", "/v2/sa/look", "/v3/sa/host", "/v1/sa/host"])
    assert.deepEqual(await ask(path, form(S, B), other), [400, "bad\n"], path);
  assert.equal(asked, now, "an unknown game does not reach an object");
  assert.deepEqual([...cells.keys()].sort(), [kOld, ...kSections.keys()].sort(), "no object but these");
  let share = 90;
  env.PER_ADDRESS = { limit: async () => ({ success: share-- > 0 }) };
  for (let i = 0; i < 90; ++i) await ask("/v2/lcs/join", `room=${i.toString(16).padStart(32, "7")}`, other);
  assert.ok(asked - now <= 90, "whoever makes the server look around gets no more requests to the objects than others: " + (asked - now));
  env.PER_ADDRESS = undefined;
});

const at = (sections, now, looks = new Looks()) => (path, body, from = "ip") => { // the server with a made-up clock
  const where = sectionOf(path), ask = where && parse(where.path, body);
  return ask ? serve(where.section, ask, async (s, a) => sections.get(s).answer(a, from, now()), () => looks.may(where.section, ask.room, now())) : [400, "bad\n"];
};
const fresh = () => new Map([kOld, ...kSections.keys()].map((s) => [s, new Rooms(1e9)]));

await check("the sections: limits and totals of their own, a look only for the card and not often", async () => {
  let now = 20_000 * 86_400_000;
  const sections = fresh(), ask = at(sections, () => now), empty = await allStats(async () => new Rooms().stats());
  const hosts = (path, box = B) => ask(path, `room=${R}&card=${D}&box=${box}`), looks = (path) => ask(path, `room=${R}`);
  assert.deepEqual(await looks("/v2/sa/join"), [404, "none\n"]);
  await hosts("/v2/vcs/host");
  assert.deepEqual(await looks("/v2/sa/join"), [404, "none\n"], "it has looked a moment ago");
  now += 60_000;
  assert.deepEqual(await looks("/v2/sa/join"), [200, `ok 5 vcs\n${D}\n`]);
  assert.deepEqual(await looks("/v2/vcs/join"), [200, `ok 5\n${D}\n`], "in the right section there is no word");
  assert.deepEqual(sections.get("vcs").rooms.get(R).guests, {}, "a look leaves nothing behind");
  await hosts("/v1/host", C), now += 60_000;
  assert.deepEqual(await looks("/v2/sa/join"), [200, `ok 5 old\n${D}\n`], "the old section comes first: it can be the same game");
  assert.deepEqual(await ask("/v2/sa/gone", `room=${R}`), [200, "ok\n"]);
  assert.equal(sections.get("vcs").rooms.size, 1, "gone means the own section only");
  const all = await allStats(async (s) => sections.get(s).stats());
  assert.match(all, /^day\(UTC\) games guests most_games_at_once\n2024-10-04 1 0 1\ntotal 1 0 1\n\n/, "the old lines are where they were");
  assert.match(all, /\nGTA Vice City Stories\nday.*\n2024-10-04 1 0 1\ntotal 1 0 1\n$/);
  assert.equal(all.replace(/^2024.*\n/gm, "").replace(/\d/g, "0"), empty.replace(/\d/g, "0"), "totals and nothing else");
  const l = new Looks();
  let n = 0;
  for (let i = 0; i < 5000; ++i) n += l.may("sa", "r" + i, 0);
  assert.equal(n, 20, "a flood of room numbers: twenty looks a minute");
});

// What the game does with these answers (src/net/meet.cpp), in short. `via(path, body)`: [status, text], or it throws: no answer
class Player {
  constructor(via, section, isHost, version = section) { Object.assign(this, { via, section, isHost, version, old: false, nones: 0, state: "", next: 0, asked: 0 }); }
  async ask(what, form) {
    for (;;) {
      ++this.asked;
      const [status, body] = await this.via((this.old ? "/v1/" : `/v2/${this.section}/`) + what, `room=${R}` + form);
      if (this.old || status !== 400 || body !== "bad\n") return [status, body];
      this.old = true; // a server from before the sections: once, and from then on the old way
    }
  }
  async step(now) {
    if (now < this.next || this.done) return;
    this.next = now + 5000;
    let status, body;
    try {
      [status, body] = await this.ask(this.isHost ? "host" : "join", this.isHost ? `&card=${this.version}&box=${B}` : this.card ? `&guest=${G}&box=${C}` : "");
    } catch { return; }
    const [, seconds, word, box] = /^ok (\d+)(?: (\w+))?\n(?:([0-9a-f]+)\n)?$/.exec(body) ?? [];
    if (this.isHost) return void (status === 200 && ((this.state = "open"), (this.next = now + 1000 * seconds), box && (this.done = box === C)));
    if (status === 404) {
      this.state = "none";
      if (this.old && (this.card || ++this.nones % 4 === 0)) this.old = false, (this.next = this.card ? now : this.next); // the server may have changed, or this was one computer of it
      if (++this.misses > 12) this.next = now + 15_000;
      return void (this.card = undefined);
    }
    if (status !== 200) return;
    if (this.card) return void (word === "seen" && (this.done = box === B));
    if (box !== this.version) return void ((this.state = "other"), (this.done = true));
    if (word === "old") this.old = true;
    (this.card = box), (this.next = now);
  }
  misses = 0;
}
const version = (n) => n.toString(16).padStart(kCardDigits, "0"); // (a card is a box; here it is the version number alone)

await check("two of one release always meet: old server, new server, changed in between, a request lost", async () => {
  let longest = 0, slowest = "", runs = 0;
  const change = [0, 1000, 8000, 30_000, 100_000, 300_000, Infinity]; // when a computer of Cloudflare's has the new server
  for (const back of [Infinity, 60_000, 200_000]) // when it goes back to the old one
    for (const hostSees of change) for (const guestSees of change) for (const [hostAt, guestAt] of [[0, 2000], [0, 40_000], [20_000, 0], [90_000, 0]])
      for (const fault of ["", "lost", "503", "page"]) for (const nth of fault ? [1, 2, 3] : [0]) {
        if ((hostSees === Infinity) !== (guestSees === Infinity)) continue; // for ever only half changed: that does not exist
        let now = 0;
        const sections = fresh(), server = at(sections, () => now);
        const via = (from) => {
          let n = 0;
          return async (path, body) => {
            if (fault && ++n === nth) {
              if (fault === "503") return [503, "busy\n"];
              if (fault === "page") return [400, "<html>400 Bad Request</html>"];
              throw new Error("no answer");
            }
            if (now >= from && now < back) return server(path, body);
            return path.startsWith("/v1/") ? sections.get(kOld).answer(parse(path, body), "ip", now) : [400, "bad\n"];
          };
        };
        const h = new Player(via(hostSees), "sa", true, version(1)), g = new Player(via(guestSees), "sa", false, version(1));
        for (; !(g.done && h.done) && now < 900_000; now += 1000) {
          if (now >= hostAt) await h.step(now);
          if (now >= guestAt) await g.step(now);
        }
        const what = `host sees the new server from ${hostSees}, guest from ${guestSees}, back ${back}, start ${hostAt}/${guestAt}, fault ${fault} ${nth}`;
        assert.ok(g.done && h.done && g.state !== "other", "they meet: " + what);
        const calm = Math.max(hostAt, guestAt, ...[hostSees, guestSees, back].filter((t) => t <= now)); // from when on nothing changes any more
        if (now - calm > longest) (longest = now - calm), (slowest = what);
        ++runs;
      }
  console.log(`     ${runs} ways, the longest took ${longest / 1000} s after the last change (${slowest})`);
  assert.ok(longest <= 120_000, "and soon enough: " + longest);
});

await check("a code of another game or release: every pair is told, nobody is let in", async () => {
  const releases = [["old", 1], ["sa", 2], ["bully", 3], ["lcs", 4], ["vcs", 5]]; // "old": San Andreas 0.1.2
  for (const [hosts, hv] of releases) for (const [looks, gv] of releases) {
    const sections = fresh(), server = at(sections, () => 0);
    const h = new Player(server, hosts, true, version(hv)), g = new Player(server, looks, false, version(gv));
    h.old = hosts === "old", g.old = looks === "old";
    await h.step(0), await g.step(0);
    assert.equal(g.state === "other", hosts !== looks, `${looks} with a code of ${hosts}`);
    assert.equal(g.asked, 1, "one request tells it");
  }
});

await check("node.mjs answers like the Worker", async () => {
  const child = spawn(process.execPath, [fileURLToPath(new URL("node.mjs", import.meta.url))], { env: { ...process.env, PORT: "0" }, stdio: ["ignore", "pipe", "inherit"] });
  try {
    const url = await new Promise((done) => child.stdout.once("data", (d) => done(/http:\S+/.exec(String(d))[0])));
    const ask = async (path, body, from = "192.0.2.9") => {
      const a = await fetch(url + path, { method: "POST", body, headers: { "x-forwarded-for": "1.1.1.1, " + from } });
      return [a.status, await a.text()];
    };
    assert.equal(await (await fetch(url)).text(), "meeting point: ok\n");
    assert.deepEqual(await ask("v1/host", `room=${R}&card=${D}&box=${B}`), [200, "ok 5\n"]);
    assert.deepEqual(await ask("v1/join", `room=${R}`), [200, `ok 5\n${D}\n`]);
    assert.match(await (await fetch(url + "stats")).text(), /^day.*\n.* 1 0 1\ntotal 1 0 1\n\n/);
    assert.deepEqual(await ask("v1/join", "x".repeat(100_000)), [400, "bad\n"]);
    assert.deepEqual(await ask("v2/lcs/join", `room=${R}`), [200, `ok 5 old\n${D}\n`]);
    assert.deepEqual(await ask("v2/nogame/join", `room=${R}`), [400, "bad\n"]);
    assert.deepEqual(await ask("v2/bully/host", `room=${C.slice(0, 32)}&card=${D}&box=${B}`), [200, "ok 5\n"]);
    assert.deepEqual(await ask("v2/bully/join", `room=${C.slice(0, 32)}&guest=${G}&box=${C}`), [200, `ok 5 waiting\n${B}\n`]);
    assert.deepEqual(await ask("v1/join", `room=${C.slice(0, 32)}`), [200, `ok 5\n${D}\n`]);
    let last;
    for (let i = 0; i < 100; ++i) last = await ask("v1/join", `room=${R}`);
    assert.equal(last[0], 429);
    assert.equal((await ask("v1/join", `room=${R}`, "192.0.2.10"))[0], 200);
  } finally {
    child.kill();
  }
});
console.log(`${checks} checks passed`);
