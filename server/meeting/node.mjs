// The same meeting point without Cloudflare, for the tests: `node node.mjs` (Node 20 or newer, no packages). It listens on this computer only.
// PORT=8787, HOST=127.0.0.1. (On the internet it would need a web server with a certificate in front of it.)
import { createServer } from "node:http";
import { Rooms, Looks, parse, sectionOf, serve, allStats, askerOf, kMostBytes, kSections, kOld } from "./rooms.mjs";

const perAddress = Number(process.env.PER_ADDRESS) || undefined; // the game's tests all come from one address
const sections = new Map([kOld, ...kSections.keys()].map((name) => [name, new Rooms(perAddress)]));
const looks = new Looks();
const port = Number(process.env.PORT ?? 8787), host = process.env.HOST ?? "127.0.0.1";

const server = createServer({ requestTimeout: 10_000, headersTimeout: 5_000, maxHeaderSize: 8192 }, (request, response) => {
  const say = (status, body) => {
    response.writeHead(status, { "content-type": "text/plain", "cache-control": "no-store" }).end(body);
  };
  if (request.method === "GET" && request.url === "/") return say(200, "meeting point: ok\n");
  if (request.method === "GET" && request.url === "/stats") return allStats(async (name) => sections.get(name).stats()).then((all) => say(200, all)); // since it was started
  const where = sectionOf(request.url);
  const length = Number(request.headers["content-length"] ?? NaN);
  if (request.method !== "POST" || !where || !(length > 0 && length <= kMostBytes)) return say(400, "bad\n");
  let body = "";
  request.setEncoding("latin1");
  request.on("data", (more) => (body += more));
  request.on("end", async () => {
    const ask = parse(where.path, body);
    if (!ask) return say(400, "bad\n");
    // the web server in front says who asks; nobody else is believed
    const near = /^(::ffff:)?127\.|^::1$/.test(request.socket.remoteAddress ?? "");
    const said = near ? String(request.headers["x-forwarded-for"] ?? "").split(",").pop().trim() : "";
    const from = askerOf(said || request.socket.remoteAddress || "");
    const go = async (name, ask) => {
      const rooms = sections.get(name), answer = rooms.answer(ask, from, Date.now());
      rooms.changed.clear(); // there is no disk
      return answer;
    };
    say(...(await serve(where.section, ask, go, () => looks.may(where.section, ask.room, Date.now()))));
  });
});
server.maxConnections = 500;
setInterval(() => sections.forEach((rooms) => rooms.tidy(Date.now())), 60_000).unref();
server.listen(port, host, () => console.log(`meeting point: http://${host}:${server.address().port}/`));
