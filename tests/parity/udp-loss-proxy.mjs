#!/usr/bin/env node
import dgram from "node:dgram";

function parseHostPort(spec) {
  const m = /^\[([^\]]+)\]:(\d+)$/.exec(spec) || /^([^:]+):(\d+)$/.exec(spec);
  if (!m) throw new Error(`Invalid host:port: ${spec}`);
  return { host: m[1], port: Number(m[2]) };
}

function parseArgs(argv) {
  const opts = {
    listen: "127.0.0.1:18776",
    target: "127.0.0.1:18775",
    loss: 0.2,
    burstLen: 4,
    seed: 42,
    dir: "both",
    statsInterval: 0,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--listen" && argv[i + 1]) opts.listen = argv[++i];
    else if (a === "--target" && argv[i + 1]) opts.target = argv[++i];
    else if (a === "--loss" && argv[i + 1]) opts.loss = Number(argv[++i]);
    else if (a === "--burst-len" && argv[i + 1]) opts.burstLen = Number(argv[++i]);
    else if (a === "--seed" && argv[i + 1]) opts.seed = Number(argv[++i]) >>> 0;
    else if (a === "--dir" && argv[i + 1]) opts.dir = argv[++i];
    else if (a === "--stats-interval" && argv[i + 1]) opts.statsInterval = Number(argv[++i]);
    else if (a === "--help" || a === "-h") {
      console.log(
        "Usage: udp-loss-proxy.mjs --listen H:P --target H:P [--loss 0.20] [--burst-len 4] [--seed 42] [--dir both|s2c|c2s] [--stats-interval MS]",
      );
      process.exit(0);
    } else {
      throw new Error(`Unknown argument: ${a}`);
    }
  }
  if (!(opts.loss >= 0 && opts.loss < 1)) throw new Error("--loss must be in [0, 1)");
  if (!(opts.burstLen >= 1)) throw new Error("--burst-len must be >= 1");
  if (!["both", "s2c", "c2s"].includes(opts.dir)) throw new Error("--dir must be both, s2c, or c2s");
  return opts;
}

function makeRng(seed) {
  let s = seed >>> 0;
  return () => {
    s = (s + 0x6d2b79f5) >>> 0;
    let t = Math.imul(s ^ (s >>> 15), 1 | s);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

class GilbertElliott {
  constructor(loss, burstLen, seed) {
    this.rng = makeRng(seed);
    this.r = loss === 0 ? 1 : 1 / burstLen;
    this.p = loss === 0 ? 0 : (loss * this.r) / (1 - loss);
    this.inBad = false;
    this.total = 0;
    this.dropped = 0;
  }

  shouldDrop() {
    this.total++;
    const roll = this.rng();
    if (this.inBad) {
      if (roll < this.r) this.inBad = false;
    } else if (roll < this.p) {
      this.inBad = true;
    }
    if (this.inBad) {
      this.dropped++;
      return true;
    }
    return false;
  }
}

function main() {
  const opts = parseArgs(process.argv.slice(2));
  const listen = parseHostPort(opts.listen);
  const target = parseHostPort(opts.target);
  const family = listen.host.includes(":") ? "udp6" : "udp4";
  const targetFamily = target.host.includes(":") ? "udp6" : "udp4";

  const geC2S = new GilbertElliott(opts.dir === "s2c" ? 0 : opts.loss, opts.burstLen, opts.seed);
  const geS2C = new GilbertElliott(opts.dir === "c2s" ? 0 : opts.loss, opts.burstLen, opts.seed ^ 0x9e3779b9);

  const front = dgram.createSocket(family);
  const peers = new Map();

  front.on("message", (msg, rinfo) => {
    const key = `${rinfo.address}:${rinfo.port}`;
    let entry = peers.get(key);
    if (!entry) {
      const upstream = dgram.createSocket(targetFamily);
      entry = { upstream, rinfo, lastAt: Date.now() };
      peers.set(key, entry);
      upstream.on("message", (reply) => {
        entry.lastAt = Date.now();
        if (geS2C.shouldDrop()) return;
        front.send(reply, rinfo.port, rinfo.address);
      });
      upstream.on("error", (err) => {
        console.error(`udp-loss-proxy upstream error (${key}):`, err.message);
      });
    }
    entry.lastAt = Date.now();
    if (geC2S.shouldDrop()) return;
    entry.upstream.send(msg, target.port, target.host);
  });

  const reaper = setInterval(() => {
    const cutoff = Date.now() - 60_000;
    for (const [k, entry] of peers) {
      if (entry.lastAt < cutoff) {
        entry.upstream.close();
        peers.delete(k);
      }
    }
  }, 15_000);
  reaper.unref();

  let statsTimer = null;
  if (opts.statsInterval > 0) {
    statsTimer = setInterval(() => {
      const c2sPct = geC2S.total ? ((geC2S.dropped * 100) / geC2S.total).toFixed(1) : "0.0";
      const s2cPct = geS2C.total ? ((geS2C.dropped * 100) / geS2C.total).toFixed(1) : "0.0";
      console.log(`c2s=${geC2S.dropped}/${geC2S.total} (${c2sPct}%) s2c=${geS2C.dropped}/${geS2C.total} (${s2cPct}%)`);
    }, opts.statsInterval);
  }

  const shutdown = () => {
    if (statsTimer) clearInterval(statsTimer);
    clearInterval(reaper);
    for (const entry of peers.values()) {
      try {
        entry.upstream.close();
      } catch {}
    }
    peers.clear();
    try {
      front.close();
    } catch {}
    process.exit(0);
  };
  process.on("SIGINT", shutdown);
  process.on("SIGTERM", shutdown);

  front.bind(listen.port, listen.host, () => {
    const addr = front.address();
    console.log(
      `udp-loss-proxy listening on ${addr.address}:${addr.port} -> ${target.host}:${target.port} (loss=${(opts.loss * 100).toFixed(1)}% burst=${opts.burstLen} seed=${opts.seed} dir=${opts.dir})`,
    );
  });
}

main();
