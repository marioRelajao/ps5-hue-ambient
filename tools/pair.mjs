#!/usr/bin/env node
/*
 * Pairs ps5-hue-ambient with a Hue bridge and writes config.ini.
 *
 *   node tools/pair.mjs                       # find the bridge, pair, pick an area
 *   node tools/pair.mjs --bridge 192.168.1.50 --out config.ini
 *   node tools/pair.mjs --bridge 192.168.1.50 --app-key K --client-key C   # reuse a pairing
 *
 * Needs Node 18+ and nothing else. Run it on any computer on the same
 * network as the bridge, then copy config.ini to /data/hue-ambient/ on the PS5.
 *
 * Steps:
 *   1. Find the bridge (--bridge, or the Hue discovery service).
 *   2. Record the SHA-256 fingerprint of its certificate. The payload refuses
 *      a bridge whose certificate differs, so nothing else on the network can
 *      pose as it.
 *   3. Ask you to press the link button and create an application key plus
 *      the entertainment client key (the DTLS pre-shared key).
 *   4. List the entertainment areas, let you pick one, and save its id and
 *      every channel's position.
 */
import fs from "node:fs";
import https from "node:https";
import readline from "node:readline/promises";
import tls from "node:tls";

const args = parseArgs(process.argv.slice(2));
if (args.help) {
  console.log(fs.readFileSync(new URL(import.meta.url)).toString().split("*/")[0]);
  process.exit(0);
}

const OUT = args.out || "config.ini";

main().catch((err) => {
  console.error(`\nError: ${err.message}`);
  process.exit(1);
});

async function main() {
  const { host, port } = await findBridge();
  console.log(`Bridge: ${host}${port !== 443 ? `:${port}` : ""}`);

  const fingerprint = await certificateFingerprint(host, port);
  console.log(`Certificate SHA-256: ${fingerprint}`);
  const bridge = { host, port, fingerprint };

  const config = await getJson(bridge, "GET", "/api/0/config").catch(() => ({}));
  if (config.bridgeid) console.log(`Bridge id ${config.bridgeid}, API ${config.apiversion || "?"}`);

  let appKey = args["app-key"];
  let clientKey = args["client-key"];
  if (!appKey || !clientKey) {
    ({ appKey, clientKey } = await pair(bridge));
  } else {
    console.log("Using the application key and client key given on the command line.");
  }
  if (!/^[0-9a-fA-F]{32}$/.test(clientKey)) {
    throw new Error("the client key must be 32 hex digits (the bridge's 'clientkey')");
  }
  bridge.appKey = appKey;

  const res = await getJson(bridge, "GET", "/clip/v2/resource/entertainment_configuration");
  if (res.errors?.length) throw new Error(res.errors.map((e) => e.description).join("; "));
  const areas = res.data || [];
  if (!areas.length) {
    throw new Error("this bridge has no entertainment area. Create one in the Hue app " +
      "(Settings > Entertainment areas > TV), then run this again.");
  }
  const area = await pickArea(areas);
  const channels = (area.channels || []).map((c) => ({
    id: c.channel_id,
    x: c.position?.x ?? 0,
    y: c.position?.y ?? 0,
    z: c.position?.z ?? 0,
    lights: (c.members || []).length,
  }));
  if (!channels.length) throw new Error(`area "${areaName(area)}" has no channels`);
  if (channels.length > 20) throw new Error("an entertainment area streams at most 20 channels");

  fs.writeFileSync(OUT, renderConfig({ bridge, appKey, clientKey, area, channels }));
  console.log(`\nWrote ${OUT} for area "${areaName(area)}" (${channels.length} channel(s)).`);
  console.log("Copy it to the console, e.g. with the PS5's FTP server on port 2121:");
  console.log(`  curl --ftp-create-dirs -T ${OUT} ftp://<ps5-ip>:2121/data/hue-ambient/config.ini`);
}

/* ---------- bridge discovery and HTTPS ---------- */

async function findBridge() {
  if (args.bridge) {
    const [host, p] = String(args.bridge).split(":");
    return { host, port: p ? Number(p) : 443 };
  }
  console.log("Looking for bridges through discovery.meethue.com ...");
  let found = [];
  try {
    found = await new Promise((resolve, reject) => {
      https.get("https://discovery.meethue.com/", (res) => {
        let body = "";
        res.on("data", (d) => (body += d));
        res.on("end", () => {
          try { resolve(JSON.parse(body)); } catch (e) { reject(e); }
        });
      }).on("error", reject);
    });
  } catch (e) {
    throw new Error(`discovery failed (${e.message}); pass --bridge <ip> (Hue app > Settings > Bridges)`);
  }
  if (!Array.isArray(found) || !found.length) {
    throw new Error("no bridge found; pass --bridge <ip> (Hue app > Settings > Bridges)");
  }
  if (found.length > 1) {
    found.forEach((b, i) => console.log(`  [${i + 1}] ${b.internalipaddress} (${b.id})`));
    const n = Number(await ask(`Which bridge? [1-${found.length}] `, "1"));
    found = [found[Math.max(1, Math.min(found.length, n)) - 1]];
  }
  return { host: found[0].internalipaddress, port: found[0].port || 443 };
}

function certificateFingerprint(host, port) {
  return new Promise((resolve, reject) => {
    const sock = tls.connect({ host, port, rejectUnauthorized: false, servername: undefined }, () => {
      const cert = sock.getPeerCertificate();
      sock.end();
      if (!cert?.fingerprint256) reject(new Error("the bridge sent no certificate"));
      else resolve(cert.fingerprint256);
    });
    sock.setTimeout(8000, () => sock.destroy(new Error(`no answer from ${host}:${port}`)));
    sock.on("error", reject);
  });
}

function getJson(bridge, method, path, body) {
  return new Promise((resolve, reject) => {
    const payload = body ? JSON.stringify(body) : null;
    const req = https.request({
      host: bridge.host,
      port: bridge.port,
      method,
      path,
      rejectUnauthorized: false,  // self-signed; the fingerprint is checked below instead
      agent: false,
      headers: {
        Accept: "application/json",
        ...(bridge.appKey ? { "hue-application-key": bridge.appKey } : {}),
        ...(payload ? { "Content-Type": "application/json", "Content-Length": Buffer.byteLength(payload) } : {}),
      },
      timeout: 8000,
    }, (res) => {
      const seen = res.socket.getPeerCertificate()?.fingerprint256;
      if (seen !== bridge.fingerprint) {
        res.destroy();
        return reject(new Error("the bridge certificate changed during pairing"));
      }
      let text = "";
      res.on("data", (d) => (text += d));
      res.on("end", () => {
        try { resolve(JSON.parse(text)); }
        catch { reject(new Error(`HTTP ${res.statusCode} with a non-JSON body on ${path}`)); }
      });
    });
    req.on("timeout", () => req.destroy(new Error(`timed out on ${path}`)));
    req.on("error", reject);
    if (payload) req.write(payload);
    req.end();
  });
}

/* ---------- pairing ---------- */

async function pair(bridge) {
  console.log("\nPress the round link button on top of the Hue bridge now (you have 60 seconds).");
  const deadline = Date.now() + 60000;
  let announced = false;
  while (Date.now() < deadline) {
    const res = await getJson(bridge, "POST", "/api", {
      devicetype: "ps5-hue-ambient#ps5",
      generateclientkey: true,
    });
    const item = Array.isArray(res) ? res[0] : res;
    if (item?.success?.username && item.success.clientkey) {
      console.log("Paired.");
      return { appKey: item.success.username, clientKey: item.success.clientkey };
    }
    if (item?.error?.type !== 101) {
      throw new Error(`pairing refused: ${item?.error?.description || JSON.stringify(res)}`);
    }
    if (!announced) {
      process.stdout.write("Waiting for the button");
      announced = true;
    }
    process.stdout.write(".");
    await new Promise((r) => setTimeout(r, Number(args["poll-ms"] || 2000)));
  }
  throw new Error("the link button was not pressed in time");
}

/* ---------- area choice and config file ---------- */

function areaName(a) {
  return a.metadata?.name || a.name || a.id;
}

async function pickArea(areas) {
  if (args.area) {
    const want = String(args.area).toLowerCase();
    const hit = areas.find((a) => a.id === args.area || areaName(a).toLowerCase() === want);
    if (!hit) throw new Error(`no entertainment area named or with id "${args.area}"`);
    return hit;
  }
  if (areas.length === 1 || args.yes) return areas[0];
  console.log("\nEntertainment areas:");
  areas.forEach((a, i) =>
    console.log(`  [${i + 1}] ${areaName(a)} (${a.configuration_type || "?"}, ${(a.channels || []).length} channels)`));
  const n = Number(await ask(`Which one? [1-${areas.length}] `, "1"));
  return areas[Math.max(1, Math.min(areas.length, n)) - 1];
}

function renderConfig({ bridge, appKey, clientKey, area, channels }) {
  const f = (v) => Number(v).toFixed(3);
  const lines = [
    "# ps5-hue-ambient configuration, written by tools/pair.mjs",
    `# on ${new Date().toISOString()} for area "${areaName(area)}".`,
    "# Copy to /data/hue-ambient/config.ini on the PS5.",
    "",
    "# --- bridge (keep private: the keys control your lights) ---",
    `bridge_ip = ${bridge.host}`,
    ...(bridge.port !== 443 ? [`rest_port = ${bridge.port}`] : []),
    `app_key = ${appKey}`,
    `client_key = ${clientKey}`,
    `area_id = ${area.id}`,
    `bridge_cert_sha256 = ${bridge.fingerprint}`,
    "",
    "# --- channels: x (left -1 .. right 1), y (back -1 .. front 1), z (floor -1 .. ceiling 1) ---",
    "# Each light follows the part of the picture at its x and z. To choose a",
    "# screen box yourself: zone.<id> = left top right bottom   (0..1, e.g. 0 0 0.3 1)",
    ...channels.map((c) => `channel.${c.id} = ${f(c.x)} ${f(c.y)} ${f(c.z)}    # ${c.lights} light(s)`),
    "",
    "# --- look (defaults shown) ---",
    "# brightness = 1.0       # 0..1",
    "# min_brightness = 0.0   # keep a glow in dark scenes, 0..1",
    "# saturation = 1.2       # 1 = as on screen",
    "# gamma = 1.0",
    "# smoothing_ms = 120     # higher = calmer, lower = snappier",
    "# zone_size = 0.35       # size of each light's screen box",
    "# vertical_axis = z      # z: height picks the screen row; y: front/back does",
    "# letterbox = 1          # ignore black bars",
    "",
    "# --- capture and timing (defaults shown) ---",
    "# sample_hz = 12         # pictures decoded per second",
    "# stream_hz = 50         # packets per second to the bridge",
    "# capture_bitrate = 10000000",
    "# decode_threads = 1",
    "# hfr_off = 1            # turn 120 Hz Output off while running (needed for capture)",
    "# idle_timeout_s = 15    # no new pictures this long: release the lights",
    "# area_check_s = 30      # how often to check the area is still ours",
    "",
  ];
  return lines.join("\n");
}

/* ---------- small helpers ---------- */

async function ask(question, fallback) {
  if (!process.stdin.isTTY) return fallback;
  const rl = readline.createInterface({ input: process.stdin, output: process.stdout });
  const answer = await rl.question(question);
  rl.close();
  return answer.trim() || fallback;
}

function parseArgs(argv) {
  const out = {};
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (!a.startsWith("--")) continue;
    const key = a.slice(2);
    if (key === "yes" || key === "help") out[key] = true;
    else out[key] = argv[++i];
  }
  return out;
}
