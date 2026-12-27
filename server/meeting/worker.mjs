// The meeting point on Cloudflare: a Worker in front of one Durable Object for each section (free plan). The logic is in rooms.mjs.
import { Rooms, Looks, parse, sectionOf, serve, allStats, askerOf, kMostBytes, kStatsMs } from "./rooms.mjs";

const text = (status, body) => new Response(body, { status, headers: { "content-type": "text/plain", "cache-control": "no-store" } });

const kDay = "day:", kCountEveryMs = 10_000; // on the disk: "day:2026-12-17", and the rooms by their number
const looks = new Looks();
const kLookCosts = 4; // a look asks four more objects, so it takes four more of the asker's requests a minute: nobody reaches the objects more often with it
let stats = { at: -Infinity, body: "" }; // the last answer to /stats, kept by each of Cloudflare's computers

export default {
  async fetch(request, env) {
    const { pathname } = new URL(request.url);
    if (request.method === "GET" && pathname === "/") return text(200, "meeting point: ok\n");
    if (request.method === "GET" && pathname === "/stats") return this.stats(request, env);
    // the cheap refusals first: nothing of this reaches the Durable Object
    const where = sectionOf(pathname);
    const length = Number(request.headers.get("content-length") ?? NaN);
    if (request.method !== "POST" || !where || !(length > 0 && length <= kMostBytes)) return text(400, "bad\n");
    const from = askerOf(request.headers.get("cf-connecting-ip") ?? "");
    if (env.PER_ADDRESS && !(await env.PER_ADDRESS.limit({ key: from })).success) return text(429, "busy\n");
    const ask = parse(where.path, await request.text());
    if (!ask) return text(400, "bad\n");
    const go = async (section, ask) => {
      const answer = await env.MEETING.get(env.MEETING.idFromName(section)).fetch("https://meeting/", { method: "POST", body: JSON.stringify({ ask, from }) });
      return [answer.status, await answer.text()];
    };
    const may = async () => {
      if (!looks.may(where.section, ask.room, Date.now())) return false;
      for (let i = 0; env.PER_ADDRESS && i < kLookCosts; ++i) if (!(await env.PER_ADDRESS.limit({ key: from })).success) return false;
      return true;
    };
    try {
      return text(...(await serve(where.section, ask, go, may)));
    } catch {
      return text(503, "busy\n");
    }
  },

  async stats(request, env) {
    const now = Date.now();
    if (!(now - stats.at < kStatsMs)) {
      if (env.PER_ADDRESS && !(await env.PER_ADDRESS.limit({ key: askerOf(request.headers.get("cf-connecting-ip") ?? "") })).success) return text(429, "busy\n");
      try {
        stats = { at: now, body: await allStats(async (section) => (await env.MEETING.get(env.MEETING.idFromName(section)).fetch("https://meeting/stats")).text()) };
      } catch {
        return text(503, "busy\n");
      }
    }
    return new Response(stats.body, { headers: { "content-type": "text/plain", "cache-control": "public, max-age=60" } });
  },
};

export class Meeting {
  #rooms = new Rooms();
  #storage;
  #countedAt = -Infinity;

  constructor(state) {
    this.#storage = state.storage;
    // Cloudflare puts an object that has nothing to do to sleep after some ten seconds: what it knew is on its disk
    state.blockConcurrencyWhile(async () => {
      for (const [name, what] of await this.#storage.list())
        name.startsWith(kDay) ? this.#rooms.days.set(name.slice(kDay.length), what) : this.#rooms.rooms.set(name, what);
    });
  }

  async #write() {
    const rooms = this.#rooms;
    const work = [...rooms.changed].map((name) => {
      const room = rooms.rooms.get(name);
      return room ? this.#storage.put(name, room) : this.#storage.delete(name);
    });
    rooms.changed.clear();
    // The totals go along, at most every ten seconds: a flood must not double what is written. The rest waits for the next one or the alarm
    const now = Date.now();
    if (rooms.countedAnew.size && now - this.#countedAt >= kCountEveryMs) {
      this.#countedAt = now;
      for (const name of rooms.countedAnew) work.push(rooms.days.has(name) ? this.#storage.put(kDay + name, rooms.days.get(name)) : this.#storage.delete(kDay + name));
      rooms.countedAnew.clear();
    }
    await Promise.all(work);
    if ((rooms.rooms.size || rooms.countedAnew.size) && (await this.#storage.getAlarm()) === null) await this.#storage.setAlarm(Date.now() + 120_000);
  }

  async fetch(request) {
    if (request.method === "GET") return text(200, this.#rooms.stats());
    const { ask, from } = await request.json();
    const [status, body] = this.#rooms.answer(ask, from, Date.now());
    if (this.#rooms.changed.size) await this.#write();
    return text(status, body);
  }

  async alarm() { // every two minutes while there is a room: what is over leaves the disk
    this.#rooms.tidy(Date.now());
    await this.#write();
  }
}
