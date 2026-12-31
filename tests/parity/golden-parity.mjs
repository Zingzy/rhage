#!/usr/bin/env node
import assert from "node:assert/strict";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import https from "node:https";
import { performance } from "node:perf_hooks";

const MAX_WT_CERT_MS = 14 * 24 * 60 * 60 * 1000;
const PUBLIC_ASSETS = [
  "/pulse-video-client.js",
  "/pulse-video-worker.js",
  "/pulse-audio-worklet.js",
  "/pulse-viewer.js",
];

function parseArgs(argv) {
  const opts = {
    http: "http://127.0.0.1:18774",
    wt: "",
    token: "",
    certPath: "",
    json: false,
    allowNoVideo: false,
    frameTimeoutMs: 4000,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--http" && argv[i + 1]) opts.http = argv[++i];
    else if (a === "--wt" && argv[i + 1]) opts.wt = argv[++i];
    else if (a === "--token" && argv[i + 1]) opts.token = argv[++i];
    else if (a === "--cert" && argv[i + 1]) opts.certPath = argv[++i];
    else if (a === "--frame-timeout-ms" && argv[i + 1]) opts.frameTimeoutMs = Number(argv[++i]);
    else if (a === "--json") opts.json = true;
    else if (a === "--allow-no-video") opts.allowNoVideo = true;
    else if (a === "--help" || a === "-h") {
      console.log(
        "Usage: golden-parity.mjs --http URL [--wt URL] [--token TOK] [--cert FILE] [--frame-timeout-ms MS] [--allow-no-video] [--json]",
      );
      process.exit(0);
    } else {
      throw new Error(`Unknown argument: ${a}`);
    }
  }
  return opts;
}

function httpRequest(baseUrl, pathAndQuery, { method = "GET", headers = {}, body = null, timeoutMs = 4000 } = {}) {
  const u = new URL(pathAndQuery, baseUrl);
  const lib = u.protocol === "https:" ? https : http;
  return new Promise((resolve, reject) => {
    const req = lib.request(
      {
        protocol: u.protocol,
        hostname: u.hostname,
        port: u.port || (u.protocol === "https:" ? 443 : 80),
        path: `${u.pathname}${u.search}`,
        method,
        headers,
        timeout: timeoutMs,
        rejectUnauthorized: false,
      },
      (res) => {
        const chunks = [];
        res.on("data", (c) => chunks.push(c));
        res.on("end", () => {
          const buf = Buffer.concat(chunks);
          resolve({
            status: res.statusCode || 0,
            headers: res.headers,
            text: buf.toString("utf8"),
            buffer: buf,
          });
        });
      },
    );
    req.on("timeout", () => req.destroy(new Error(`HTTP timeout: ${method} ${u.pathname}`)));
    req.on("error", reject);
    if (body !== null) req.write(body);
    req.end();
  });
}

function decodeCertHash(input) {
  if (typeof input !== "string" || !input.trim()) return null;
  const s = input.trim();
  const hex = s.replace(/^sha-?256:/i, "").replace(/[:\s-]/g, "");
  if (/^[0-9a-fA-F]{64}$/.test(hex)) return Buffer.from(hex, "hex");
  const b64 = s.replace(/-/g, "+").replace(/_/g, "/");
  const raw = Buffer.from(b64, "base64");
  return raw.length === 32 ? raw : null;
}

function encodeWsTextFrame(str) {
  const payload = Buffer.from(str, "utf8");
  const mask = crypto.randomBytes(4);
  let header;
  if (payload.length < 126) {
    header = Buffer.alloc(2);
    header[0] = 0x81;
    header[1] = 0x80 | payload.length;
  } else if (payload.length < 65536) {
    header = Buffer.alloc(4);
    header[0] = 0x81;
    header[1] = 0x80 | 126;
    header.writeUInt16BE(payload.length, 2);
  } else {
    header = Buffer.alloc(10);
    header[0] = 0x81;
    header[1] = 0x80 | 127;
    header.writeBigUInt64BE(BigInt(payload.length), 2);
  }
  const masked = Buffer.alloc(payload.length);
  for (let i = 0; i < payload.length; i++) masked[i] = payload[i] ^ mask[i & 3];
  return Buffer.concat([header, mask, masked]);
}

function parseWsFrames(buf) {
  const frames = [];
  let off = 0;
  while (off + 2 <= buf.length) {
    const b0 = buf[off];
    const b1 = buf[off + 1];
    const opcode = b0 & 0x0f;
    const masked = (b1 & 0x80) !== 0;
    let len = b1 & 0x7f;
    let hdr = 2;
    if (len === 126) {
      if (off + 4 > buf.length) break;
      len = buf.readUInt16BE(off + 2);
      hdr = 4;
    } else if (len === 127) {
      if (off + 10 > buf.length) break;
      len = Number(buf.readBigUInt64BE(off + 2));
      hdr = 10;
    }
    const maskLen = masked ? 4 : 0;
    if (off + hdr + maskLen + len > buf.length) break;
    let payload = buf.subarray(off + hdr + maskLen, off + hdr + maskLen + len);
    if (masked) {
      const mask = buf.subarray(off + hdr, off + hdr + 4);
      const copy = Buffer.alloc(len);
      for (let i = 0; i < len; i++) copy[i] = payload[i] ^ mask[i & 3];
      payload = copy;
    }
    frames.push({ opcode, fin: (b0 & 0x80) !== 0, payload: Buffer.from(payload) });
    off += hdr + maskLen + len;
  }
  return { frames, rest: buf.subarray(off) };
}

function openRawWebSocket(baseUrl, pathAndQuery, headers = {}, timeoutMs = 4000) {
  const u = new URL(pathAndQuery, baseUrl);
  const lib = u.protocol === "https:" ? https : http;
  const key = crypto.randomBytes(16).toString("base64");
  const expectedAccept = crypto
    .createHash("sha1")
    .update(`${key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)
    .digest("base64");

  return new Promise((resolve, reject) => {
    const req = lib.request({
      protocol: u.protocol,
      hostname: u.hostname,
      port: u.port || (u.protocol === "https:" ? 443 : 80),
      path: `${u.pathname}${u.search}`,
      headers: {
        Connection: "Upgrade",
        Upgrade: "websocket",
        "Sec-WebSocket-Version": "13",
        "Sec-WebSocket-Key": key,
        ...headers,
      },
      timeout: timeoutMs,
      rejectUnauthorized: false,
    });

    req.on("response", (res) => {
      res.resume();
      resolve({ upgraded: false, status: res.statusCode || 0, headers: res.headers });
    });

    req.on("upgrade", (res, socket, head) => {
      const accept = res.headers["sec-websocket-accept"];
      if (accept !== expectedAccept) {
        socket.destroy();
        reject(new Error(`Invalid Sec-WebSocket-Accept: ${accept}`));
        return;
      }
      const queue = [];
      const waiters = [];
      let leftover = head && head.length ? Buffer.from(head) : Buffer.alloc(0);
      let closed = false;

      const pushFrame = (f) => {
        if (waiters.length) waiters.shift().resolve(f);
        else queue.push(f);
      };
      const drain = () => {
        if (!leftover.length) return;
        const parsed = parseWsFrames(leftover);
        leftover = parsed.rest;
        for (const f of parsed.frames) {
          if (f.opcode === 0x09) {
            const pong = Buffer.alloc(2 + 4 + f.payload.length);
            pong[0] = 0x8a;
            pong[1] = 0x80 | f.payload.length;
            const m = crypto.randomBytes(4);
            m.copy(pong, 2);
            for (let i = 0; i < f.payload.length; i++) pong[6 + i] = f.payload[i] ^ m[i & 3];
            socket.write(pong);
            continue;
          }
          if (f.opcode === 0x08) {
            closed = true;
            while (waiters.length) waiters.shift().resolve(null);
            continue;
          }
          pushFrame(f);
        }
      };
      drain();
      socket.on("data", (chunk) => {
        leftover = Buffer.concat([leftover, chunk]);
        drain();
      });
      socket.on("close", () => {
        closed = true;
        while (waiters.length) waiters.shift().resolve(null);
      });
      socket.on("error", () => {
        closed = true;
        while (waiters.length) waiters.shift().resolve(null);
      });

      resolve({
        upgraded: true,
        status: 101,
        headers: res.headers,
        sendJson(obj) {
          if (!closed) socket.write(encodeWsTextFrame(JSON.stringify(obj)));
        },
        nextFrame(waitMs = 3000) {
          if (queue.length) return Promise.resolve(queue.shift());
          if (closed) return Promise.resolve(null);
          return new Promise((resFrame, rejFrame) => {
            const timer = setTimeout(() => {
              const idx = waiters.findIndex((w) => w.timer === timer);
              if (idx >= 0) waiters.splice(idx, 1);
              rejFrame(new Error(`WS frame timeout after ${waitMs}ms`));
            }, waitMs);
            waiters.push({
              timer,
              resolve: (f) => {
                clearTimeout(timer);
                resFrame(f);
              },
            });
          });
        },
        close() {
          if (!closed) {
            closed = true;
            const mask = crypto.randomBytes(4);
            const closeFrame = Buffer.concat([Buffer.from([0x88, 0x80]), mask]);
            try {
              socket.write(closeFrame);
            } catch {}
            socket.end();
            socket.destroy();
          }
        },
      });
    });

    req.on("timeout", () => req.destroy(new Error(`WS upgrade timeout: ${u.pathname}`)));
    req.on("error", reject);
    req.end();
  });
}

function validateBinaryFrame(buf) {
  assert.ok(buf.length >= 1, "empty binary frame");
  const magic = buf[0];
  if (magic === 0x06) {
    assert.ok(buf.length >= 32, `0x06 video header too short: ${buf.length}`);
    const w = buf.readUInt16LE(2);
    const h = buf.readUInt16LE(4);
    assert.ok(w > 0 && h > 0, `invalid 0x06 dimensions ${w}x${h}`);
    return { kind: "video_06", flags: buf[1], width: w, height: h, bytes: buf.length };
  }
  if (magic === 0x09) {
    assert.ok(buf.length >= 13, `0x09 cursor header too short: ${buf.length}`);
    const w = buf.readUInt16LE(5);
    const h = buf.readUInt16LE(7);
    assert.ok(w > 0 && h > 0 && w <= 256 && h <= 256, `invalid 0x09 dims ${w}x${h}`);
    const plen = buf.length - 13;
    assert.ok(plen === 0 || plen === w * h * 4, `invalid 0x09 pixel length ${plen}`);
    return { kind: "cursor_09", width: w, height: h, bytes: buf.length };
  }
  if (magic === 0x04) {
    assert.ok(buf.length >= 20, `0x04 audio header too short: ${buf.length}`);
    const codec = buf[1];
    assert.ok(codec === 1 || codec === 2, `invalid 0x04 audio codec ${codec}`);
    const sr = buf.readUInt32LE(4);
    assert.ok(sr >= 8000 && sr <= 384000, `invalid 0x04 sampleRate ${sr}`);
    return { kind: "audio_04", codec, sampleRate: sr, bytes: buf.length };
  }
  if (magic === 0x53) {
    assert.ok(buf.length >= 20, `0x53 FEC shard too short: ${buf.length}`);
    const k = buf[2];
    const m = buf[3];
    const shardLen = buf.readUInt16LE(6);
    assert.ok(k > 0 && m <= 16 && k + m <= 32 && shardLen > 0, `invalid 0x53 params k=${k} m=${m} len=${shardLen}`);
    return { kind: "fec_53", k, m, shardLen, bytes: buf.length };
  }
  throw new Error(`Unexpected binary frame magic: 0x${magic.toString(16).padStart(2, "0")}`);
}

function validateX509CertificatePemOrDer(raw, expectedHash) {
  const x509 = new crypto.X509Certificate(raw);
  const pub = x509.publicKey;
  assert.equal(pub.asymmetricKeyType, "ec", `cert must use EC key, got ${pub.asymmetricKeyType}`);
  const details = pub.asymmetricKeyDetails || {};
  assert.equal(details.namedCurve, "prime256v1", `cert curve must be prime256v1 (P-256), got ${details.namedCurve}`);
  assert.equal(x509.ca, false, "WebTransport leaf cert must have CA:FALSE");
  const nb = Date.parse(x509.validFrom);
  const na = Date.parse(x509.validTo);
  assert.ok(Number.isFinite(nb) && Number.isFinite(na) && na > nb, "invalid cert validity timestamps");
  const spanMs = na - nb;
  assert.ok(spanMs <= MAX_WT_CERT_MS, `cert validity ${(spanMs / 86400000).toFixed(2)}d exceeds 14d W3C limit`);
  assert.ok(na > Date.now(), "cert already expired");
  const derHash = crypto.createHash("sha256").update(x509.raw).digest();
  if (expectedHash) {
    assert.equal(derHash.equals(expectedHash), true, "DER SHA-256 mismatch vs /wt-cert-hash");
  }
  return {
    curve: details.namedCurve,
    ca: x509.ca,
    validityDays: +(spanMs / 86400000).toFixed(2),
    sha256Hex: derHash.toString("hex"),
  };
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  const results = [];
  const authHeaders = opts.token ? { Authorization: `Bearer ${opts.token}` } : {};
  let sessionCookie = "";
  let wtInfoData = null;

  async function check(name, fn) {
    const t0 = performance.now();
    try {
      const detail = await fn();
      const ms = +(performance.now() - t0).toFixed(2);
      results.push({ name, ok: true, ms, detail: detail ?? "" });
      if (!opts.json) console.log(`  PASS  ${name} (${ms} ms)${detail ? ` — ${detail}` : ""}`);
    } catch (err) {
      const ms = +(performance.now() - t0).toFixed(2);
      const msg = err?.message || String(err);
      results.push({ name, ok: false, ms, error: msg });
      if (!opts.json) console.log(`  FAIL  ${name} (${ms} ms) — ${msg}`);
    }
  }

  if (!opts.json) console.log(`Golden Wire-Parity Harness -> ${opts.http}`);

  await check("GET /health returns 200 JSON + CORS", async () => {
    const r = await httpRequest(opts.http, "/health");
    assert.equal(r.status, 200);
    assert.equal(r.headers["access-control-allow-origin"], "*");
    const j = JSON.parse(r.text);
    assert.equal(j.ok, true);
    assert.equal(j.status, "ok");
    return `engine=${j.engine || "unknown"} version=${j.version || "unknown"}`;
  });

  await check("GET /healthz returns 200 ok", async () => {
    const r = await httpRequest(opts.http, "/healthz");
    assert.equal(r.status, 200);
    assert.equal(r.headers["access-control-allow-origin"], "*");
    assert.match(r.text.trim(), /^ok$/i);
    return r.text.trim();
  });

  await check("OPTIONS CORS preflight on /wt-info, /wt-cert-hash, /wt-punch", async () => {
    for (const ep of ["/wt-info", "/wt-cert-hash", "/wt-punch"]) {
      const r = await httpRequest(opts.http, ep, { method: "OPTIONS" });
      assert.ok(r.status === 204 || r.status === 200, `${ep} OPTIONS status=${r.status}`);
      assert.equal(r.headers["access-control-allow-origin"], "*", `${ep} missing ACAO`);
    }
    return "3/3 CORS preflights OK";
  });

  await check("Public static SDK assets served without auth", async () => {
    for (const asset of PUBLIC_ASSETS) {
      const r = await httpRequest(opts.http, asset);
      assert.equal(r.status, 200, `GET ${asset} status=${r.status}`);
      assert.ok(r.buffer.length > 0, `GET ${asset} empty`);
    }
    return `${PUBLIC_ASSETS.length}/${PUBLIC_ASSETS.length} assets OK`;
  });

  if (opts.token) {
    await check("Unauthenticated protected routes & /ws return 401", async () => {
      for (const ep of ["/stats", "/api/stats", "/wt-info", "/wt-cert-hash", "/clipboard"]) {
        const r = await httpRequest(opts.http, ep);
        assert.equal(r.status, 401, `unauth GET ${ep} = ${r.status}`);
      }
      const badTok = await httpRequest(opts.http, "/stats?token=wrong-token-value");
      assert.equal(badTok.status, 401, `bad token GET /stats = ${badTok.status}`);
      const wsUnauth = await openRawWebSocket(opts.http, "/ws");
      assert.equal(wsUnauth.upgraded, false, "unauth /ws unexpectedly upgraded");
      assert.equal(wsUnauth.status, 401, `unauth /ws status = ${wsUnauth.status}`);
      return "all rejected with 401";
    });

    await check("Auth via ?token= sets HttpOnly SameSite=Lax cookie on HTTP", async () => {
      const r = await httpRequest(opts.http, `/?token=${encodeURIComponent(opts.token)}`);
      assert.equal(r.status, 200, `/?token status=${r.status}`);
      const setCookies = r.headers["set-cookie"] || [];
      assert.ok(setCookies.length >= 1, "missing Set-Cookie header");
      const rawCookie = setCookies[0];
      assert.match(rawCookie, /HttpOnly/i);
      assert.match(rawCookie, /SameSite=Lax/i);
      sessionCookie = rawCookie.split(";")[0];
      assert.match(sessionCookie, /^(pulse_token|rhage_token)=/);
      return sessionCookie.split("=")[0];
    });

    await check("Auth via ?token= + X-Forwarded-Proto: https sets SameSite=None; Secure", async () => {
      const r = await httpRequest(opts.http, `/?token=${encodeURIComponent(opts.token)}`, {
        headers: { "X-Forwarded-Proto": "https" },
      });
      assert.equal(r.status, 200);
      const rawCookie = (r.headers["set-cookie"] || [])[0] || "";
      assert.match(rawCookie, /HttpOnly/i);
      assert.match(rawCookie, /SameSite=None/i);
      assert.match(rawCookie, /Secure/i);
      return "SameSite=None; Secure; HttpOnly";
    });

    await check("Auth via Bearer header and session cookie", async () => {
      const rBearer = await httpRequest(opts.http, "/stats", { headers: authHeaders });
      assert.equal(rBearer.status, 200);
      const rCookie = await httpRequest(opts.http, "/api/stats", {
        headers: { Cookie: sessionCookie },
      });
      assert.equal(rCookie.status, 200);
      return "Bearer + Cookie OK";
    });
  } else {
    await check("GET / returns 200 HTML", async () => {
      const r = await httpRequest(opts.http, "/");
      assert.equal(r.status, 200);
      assert.ok(r.text.includes("<!doctype") || r.text.includes("<html") || r.text.includes("<!DOCTYPE"));
      return `${r.buffer.length} bytes`;
    });
  }

  await check("GET /stats and /api/stats return valid JSON telemetry", async () => {
    const r = await httpRequest(opts.http, "/stats", { headers: authHeaders });
    assert.equal(r.status, 200);
    const j = JSON.parse(r.text);
    assert.equal(typeof j, "object");
    const r2 = await httpRequest(opts.http, "/api/stats", { headers: authHeaders });
    assert.equal(r2.status, 200);
    JSON.parse(r2.text);
    return `keys=${Object.keys(j).length}`;
  });

  await check("GET /wt-cert-hash and /wt-info contract + 13d cert metadata", async () => {
    const r1 = await httpRequest(opts.http, "/wt-cert-hash", { headers: authHeaders });
    const r2 = await httpRequest(opts.http, "/wt-info", { headers: authHeaders });
    assert.equal(r1.status, 200);
    assert.equal(r2.status, 200);
    const j1 = JSON.parse(r1.text);
    const j2 = JSON.parse(r2.text);
    assert.equal(Boolean(j1.enabled), Boolean(j2.enabled));
    wtInfoData = j1;

    if (!j1.enabled) {
      assert.ok(!opts.wt, "--wt specified but server reports WebTransport disabled");
      return "disabled (200 ok:false)";
    }

    const hashBuf = decodeCertHash(j1.hash);
    assert.ok(hashBuf && hashBuf.length === 32, `invalid 32B cert hash: ${j1.hash}`);
    assert.equal(j1.hash, j2.hash, "/wt-cert-hash and /wt-info hashes differ");
    assert.match(String(j1.algorithm || ""), /^sha-?256$/i);
    assert.ok(typeof j1.url === "string" && j1.url.startsWith("https://"), `bad WT url: ${j1.url}`);
    const expiresMs = Date.parse(j1.expires_at);
    assert.ok(Number.isFinite(expiresMs), `invalid expires_at: ${j1.expires_at}`);
    const remainingMs = expiresMs - Date.now();
    assert.ok(remainingMs > 0, "WT cert already expired");
    assert.ok(remainingMs <= MAX_WT_CERT_MS, `WT cert TTL ${(remainingMs / 86400000).toFixed(2)}d > 14d ceiling`);

    let certExtra = "";
    if (opts.certPath) {
      const certInfo = validateX509CertificatePemOrDer(fs.readFileSync(opts.certPath), hashBuf);
      certExtra = ` x509=${certInfo.curve} ca=${certInfo.ca} span=${certInfo.validityDays}d`;
    }
    return `ttl=${(remainingMs / 86400000).toFixed(2)}d url=${j1.url.split("?")[0]}${certExtra}`;
  });

  await check("WebSocket /ws upgrade + hello + ping/pong + kf + binary frames", async () => {
    const headers = sessionCookie ? { Cookie: sessionCookie } : authHeaders;
    const ws = await openRawWebSocket(opts.http, "/ws", headers);
    assert.equal(ws.upgraded, true, `WS upgrade failed: status=${ws.status}`);
    try {
      let hello = null;
      let pongRttMs = -1;
      const seenKinds = new Map();
      const pingTs = performance.now();
      let pingSent = false;
      const deadline = performance.now() + opts.frameTimeoutMs;

      while (performance.now() < deadline) {
        const remaining = Math.max(150, Math.round(deadline - performance.now()));
        let frame;
        try {
          frame = await ws.nextFrame(Math.min(remaining, 1200));
        } catch {
          if (hello && pongRttMs >= 0 && (seenKinds.size > 0 || opts.allowNoVideo)) break;
          continue;
        }
        if (!frame) break;
        if (frame.opcode === 0x01) {
          const msg = JSON.parse(frame.payload.toString("utf8"));
          if (msg.t === "hello" && !hello) {
            hello = msg;
            assert.equal(typeof msg.codec, "string");
            assert.ok(msg.w > 0 && msg.h > 0, `invalid hello dims ${msg.w}x${msg.h}`);
            ws.sendJson({ t: "ping", ts: pingTs });
            ws.sendJson({ t: "kf", force: true });
            pingSent = true;
          } else if (msg.t === "pong" && pingSent && pongRttMs < 0) {
            pongRttMs = +(performance.now() - pingTs).toFixed(2);
          }
        } else if (frame.opcode === 0x02) {
          const info = validateBinaryFrame(frame.payload);
          seenKinds.set(info.kind, (seenKinds.get(info.kind) || 0) + 1);
          if (hello && pongRttMs >= 0 && (seenKinds.has("video_06") || seenKinds.has("fec_53"))) break;
        }
      }

      assert.ok(hello, "never received hello JSON message");
      assert.ok(pongRttMs >= 0, "never received pong reply");
      if (!opts.allowNoVideo) {
        assert.ok(seenKinds.size > 0, "never received any binary frame (0x06/0x09/0x04/0x53)");
      }
      const kindsSummary = [...seenKinds.entries()].map(([k, v]) => `${k}:${v}`).join(",") || "none";
      return `hello=${hello.codec}/${hello.chroma || "?"}/${hello.w}x${hello.h} pong=${pongRttMs}ms bin=[${kindsSummary}]`;
    } finally {
      ws.close();
    }
  });

  if (opts.wt && wtInfoData?.enabled) {
    await check("WebTransport URL sanity matches --wt target", async () => {
      const target = new URL(opts.wt);
      const advertised = new URL(wtInfoData.url);
      assert.equal(advertised.protocol, "https:");
      assert.equal(advertised.port || "443", target.port || "443");
      return `${advertised.origin}${advertised.pathname}`;
    });
  }

  const failed = results.filter((r) => !r.ok);
  const summary = {
    total: results.length,
    passed: results.length - failed.length,
    failed: failed.length,
    results,
  };
  if (opts.json) console.log(JSON.stringify(summary, null, 2));
  else console.log(`\n${summary.passed}/${summary.total} golden parity checks passed.`);
  process.exit(failed.length ? 1 : 0);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
