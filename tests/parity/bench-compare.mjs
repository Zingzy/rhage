#!/usr/bin/env node
import { execFileSync, spawn } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import { performance } from "node:perf_hooks";

function parseArgs(argv) {
  const opts = {
    go: "/tmp/pulse-go-ref/bin/pulse",
    blood: "bin/rhage",
    runs: 3,
    pings: 20,
    portBase: 19400,
    json: false,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--go" && argv[i + 1]) opts.go = argv[++i];
    else if (a === "--blood" && argv[i + 1]) opts.blood = argv[++i];
    else if (a === "--runs" && argv[i + 1]) opts.runs = Math.max(1, Number(argv[++i]));
    else if (a === "--pings" && argv[i + 1]) opts.pings = Math.max(1, Number(argv[++i]));
    else if (a === "--port-base" && argv[i + 1]) opts.portBase = Number(argv[++i]);
    else if (a === "--json") opts.json = true;
    else if (a === "--help" || a === "-h") {
      console.log("Usage: bench-compare.mjs [--go PATH] [--blood PATH] [--runs 3] [--pings 20] [--port-base 19400] [--json]");
      process.exit(0);
    } else {
      throw new Error(`Unknown argument: ${a}`);
    }
  }
  return opts;
}

function percentile(values, p) {
  if (!values.length) return 0;
  const s = values.slice().sort((a, b) => a - b);
  return +s[Math.min(s.length - 1, Math.floor((s.length - 1) * p))].toFixed(2);
}

function waitForHealth(port, timeoutMs = 8000) {
  const t0 = performance.now();
  return new Promise((resolve, reject) => {
    const poll = () => {
      const req = http.get({ hostname: "127.0.0.1", port, path: "/health", timeout: 400 }, (res) => {
        res.resume();
        if (res.statusCode === 200) return resolve(performance.now() - t0);
        if (performance.now() - t0 > timeoutMs) return reject(new Error(`/health returned ${res.statusCode}`));
        setTimeout(poll, 15);
      });
      req.on("error", () => {
        if (performance.now() - t0 > timeoutMs) return reject(new Error(`Timed out waiting for /health on :${port}`));
        setTimeout(poll, 15);
      });
      req.on("timeout", () => req.destroy());
    };
    poll();
  });
}

function measureRssKb(pid) {
  const out = execFileSync("ps", ["-o", "rss=", "-p", String(pid)], { encoding: "utf8" }).trim();
  const kb = Number(out);
  return Number.isFinite(kb) ? kb : 0;
}

function encodeWsText(str) {
  const payload = Buffer.from(str, "utf8");
  const mask = crypto.randomBytes(4);
  const hdr = Buffer.alloc(2);
  hdr[0] = 0x81;
  hdr[1] = 0x80 | payload.length;
  const masked = Buffer.alloc(payload.length);
  for (let i = 0; i < payload.length; i++) masked[i] = payload[i] ^ mask[i & 3];
  return Buffer.concat([hdr, mask, masked]);
}

async function measureWsPingRtt(port, token, pings) {
  const key = crypto.randomBytes(16).toString("base64");
  return new Promise((resolve, reject) => {
    const req = http.request({
      hostname: "127.0.0.1",
      port,
      path: "/ws",
      headers: {
        Connection: "Upgrade",
        Upgrade: "websocket",
        "Sec-WebSocket-Version": "13",
        "Sec-WebSocket-Key": key,
        Authorization: `Bearer ${token}`,
      },
    });
    req.on("error", reject);
    req.on("response", (res) => {
      res.resume();
      reject(new Error(`WS upgrade failed with status ${res.statusCode}`));
    });
    req.on("upgrade", (_res, socket, head) => {
      const rtts = [];
      let leftover = head && head.length ? Buffer.from(head) : Buffer.alloc(0);
      let idx = 0;
      let sentAt = 0;
      let done = false;

      const finish = (err) => {
        if (done) return;
        done = true;
        try {
          socket.destroy();
        } catch {}
        if (err) reject(err);
        else resolve(rtts);
      };

      const sendNext = () => {
        if (idx >= pings) return finish();
        sentAt = performance.now();
        socket.write(encodeWsText(JSON.stringify({ t: "ping", ts: sentAt })));
      };

      const timer = setTimeout(() => finish(new Error("WS ping benchmark timeout")), 8000);
      socket.on("close", () => {
        clearTimeout(timer);
        if (!done) finish(new Error("WS closed before pings completed"));
      });
      socket.on("data", (chunk) => {
        leftover = Buffer.concat([leftover, chunk]);
        while (leftover.length >= 2) {
          const op = leftover[0] & 0x0f;
          const b1 = leftover[1];
          let len = b1 & 0x7f;
          let hdr = 2;
          if (len === 126) {
            if (leftover.length < 4) return;
            len = leftover.readUInt16BE(2);
            hdr = 4;
          } else if (len === 127) {
            if (leftover.length < 10) return;
            len = Number(leftover.readBigUInt64BE(2));
            hdr = 10;
          }
          if (leftover.length < hdr + len) return;
          const payload = leftover.subarray(hdr, hdr + len);
          leftover = leftover.subarray(hdr + len);
          if (op === 0x01) {
            const msg = JSON.parse(payload.toString("utf8"));
            if (msg.t === "hello") {
              sendNext();
            } else if (msg.t === "pong") {
              rtts.push(performance.now() - sentAt);
              idx++;
              if (idx >= pings) {
                clearTimeout(timer);
                return finish();
              }
              sendNext();
            }
          }
        }
      });
    });
    req.end();
  });
}

async function benchBinary(label, binPath, opts, portOffset) {
  if (!fs.existsSync(binPath)) {
    return { label, path: binPath, skipped: true, reason: "binary_not_found" };
  }
  const sizeBytes = fs.statSync(binPath).size;
  const coldStarts = [];
  const rssKbs = [];
  let wsRtts = [];

  for (let i = 0; i < opts.runs; i++) {
    const port = opts.portBase + portOffset + i;
    const token = crypto.randomBytes(12).toString("hex");
    const proc = spawn(
      binPath,
      ["serve", "--port", String(port), "--no-wt", "--token", token, "--demo"],
      { stdio: "ignore" },
    );
    try {
      const startMs = await waitForHealth(port);
      coldStarts.push(startMs);
      await new Promise((r) => setTimeout(r, 250));
      rssKbs.push(measureRssKb(proc.pid));
      if (i === 0) wsRtts = await measureWsPingRtt(port, token, opts.pings);
    } finally {
      proc.kill("SIGTERM");
      await new Promise((r) => {
        const t = setTimeout(() => {
          proc.kill("SIGKILL");
          r();
        }, 1000);
        proc.once("exit", () => {
          clearTimeout(t);
          r();
        });
      });
    }
  }

  return {
    label,
    path: binPath,
    skipped: false,
    sizeBytes,
    sizeMB: +(sizeBytes / (1024 * 1024)).toFixed(2),
    coldStartMsP50: percentile(coldStarts, 0.5),
    idleRssMBP50: +(percentile(rssKbs, 0.5) / 1024).toFixed(2),
    wsPingMsP50: percentile(wsRtts, 0.5),
    wsPingMsP95: percentile(wsRtts, 0.95),
    wsPingMsP99: percentile(wsRtts, 0.99),
  };
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  const results = [
    await benchBinary("go-pulse", opts.go, opts, 0),
    await benchBinary("blood-rhage", opts.blood, opts, 20),
  ];
  if (opts.json) {
    console.log(JSON.stringify(results, null, 2));
    return;
  }
  console.log("| Binary | Size (MB) | Cold Start p50 (ms) | Idle RSS p50 (MB) | WS Ping p50/p95/p99 (ms) |");
  console.log("| --- | ---: | ---: | ---: | ---: |");
  for (const r of results) {
    if (r.skipped) {
      console.log(`| ${r.label} | - | - | - | skipped (${r.reason}: ${r.path}) |`);
    } else {
      console.log(
        `| ${r.label} | ${r.sizeMB} | ${r.coldStartMsP50} | ${r.idleRssMBP50} | ${r.wsPingMsP50} / ${r.wsPingMsP95} / ${r.wsPingMsP99} |`,
      );
    }
  }
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
