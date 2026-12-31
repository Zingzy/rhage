#!/usr/bin/env node
// Pulse Canonical Client SDK Verification Suite (Node, zero deps)

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";

import {
  MAGIC_VIDEO_06, HEADER_SIZE_06, FLAG_IS_KEY, FLAG_IS_PAINTOVER, FLAG_IS_444,
  MAGIC_AUDIO_04, HEADER_SIZE_04, AUDIO_CODEC_PCM16, AUDIO_CODEC_OPUS,
  MAGIC_CURSOR_09, HEADER_SIZE_09,
  MAGIC_FEC_53, HEADER_SIZE_53, FEC_FLAG_KEY, FEC_FLAG_PARITY, FEC_FLAG_UDP, FEC_FLAG_MULTI,
  DEFAULT_CODEC, KF_COOLDOWN_MS, DEFAULT_WATCHDOG_MS,
  cauchyEncodeParity, cauchyRecover, parseFecShard53, CauchyFecReassembler,
  parseAudioPacket04, parseCursorPacket09, parseVideoFrame06, parseCertHash,
  selectDecoderConfig, probeCodecCapabilities, loadOptionalFecWasm,
  PulseVideoPipeline, PulseTransportLadder,
} from "./pulse-video-worker.js";
import {
  AudioPlayer, LocalKeyEcho, PulseVideoClient, mapKeysym, normPt, appendToken, decodeBarcodeRGBA,
} from "./pulse-video-client.js";
import { PulseViewerElement, registerPulseViewer } from "./pulse-viewer.js";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
let passed = 0;

async function test(name, fn) {
  const t0 = performance.now();
  await fn();
  passed++;
  console.log(`  PASS  ${name} (${(performance.now() - t0).toFixed(2)} ms)`);
}

function buildFrame06({
  flags = FLAG_IS_444, width = 1280, height = 720, epoch = 1, fid = 1,
  serverPtsUs = 16667n, grabConvUs = 1200, encUs = 2400, crfQ4 = 288,
  payload = new Uint8Array([0, 0, 0, 1, 0x65, 0x88, 0x84]),
} = {}) {
  const buf = new ArrayBuffer(HEADER_SIZE_06 + payload.byteLength);
  const u8 = new Uint8Array(buf), dv = new DataView(buf);
  u8[0] = MAGIC_VIDEO_06; u8[1] = flags;
  dv.setUint16(2, width, true); dv.setUint16(4, height, true);
  dv.setUint32(6, epoch, true); dv.setUint32(10, fid, true);
  dv.setBigUint64(14, BigInt(serverPtsUs), true);
  dv.setUint32(22, grabConvUs, true); dv.setUint32(26, encUs, true); dv.setUint16(30, crfQ4, true);
  u8.set(payload, HEADER_SIZE_06);
  return buf;
}

function buildAudio04({
  codec = AUDIO_CODEC_PCM16, channels = 2, frameMs = 20, sampleRate = 48000,
  seq = 1, serverPtsUs = 123456n, payload = new Uint8Array(3840),
} = {}) {
  const buf = new ArrayBuffer(HEADER_SIZE_04 + payload.byteLength);
  const u8 = new Uint8Array(buf), dv = new DataView(buf);
  u8[0] = MAGIC_AUDIO_04; u8[1] = codec; u8[2] = channels; u8[3] = frameMs;
  dv.setUint32(4, sampleRate, true); dv.setUint32(8, seq, true); dv.setBigUint64(12, BigInt(serverPtsUs), true);
  u8.set(payload, HEADER_SIZE_04);
  return buf;
}

function buildCursor09({ hotX = 2, hotY = 3, w = 4, h = 4, hash = 0x12345678, withPixels = true } = {}) {
  const plen = withPixels ? w * h * 4 : 0;
  const buf = new ArrayBuffer(HEADER_SIZE_09 + plen);
  const u8 = new Uint8Array(buf), dv = new DataView(buf);
  u8[0] = MAGIC_CURSOR_09;
  dv.setUint16(1, hotX, true); dv.setUint16(3, hotY, true);
  dv.setUint16(5, w, true); dv.setUint16(7, h, true); dv.setUint32(9, hash, true);
  if (plen) u8.fill(0xab, HEADER_SIZE_09);
  return buf;
}

function makeReadable(items, { hangAfter = false } = {}) {
  let i = 0;
  return {
    getReader() {
      return {
        read() {
          if (i < items.length) return Promise.resolve({ value: items[i++], done: false });
          if (hangAfter) return new Promise(() => {});
          return Promise.resolve({ value: undefined, done: true });
        },
        releaseLock() {},
      };
    },
  };
}

function makeFakeCanvas({ withOffscreen = true } = {}) {
  const listeners = new Map();
  const captured = new Set();
  const draws = [];
  const c = {
    width: 1280, height: 720, style: {},
    focus() { c.focused = true; },
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 1280, height: 720, right: 1280, bottom: 720 }),
    addEventListener: (t, fn) => listeners.set(t, fn),
    removeEventListener: (t) => listeners.delete(t),
    setPointerCapture: (id) => captured.add(id),
    releasePointerCapture: (id) => captured.delete(id),
    hasPointerCapture: (id) => captured.has(id),
    getContext: () => ({
      drawImage: (src, x, y) => draws.push({ src, x, y }),
      getImageData: (_x, _y, w, h) => ({ data: new Uint8ClampedArray(w * h * 4), width: w, height: h }),
    }),
    _listeners: listeners, _captured: captured, _draws: draws,
  };
  if (withOffscreen) c.transferControlToOffscreen = () => ({ offscreen: true });
  return c;
}

console.log("Pulse Canonical Client SDK Verification Suite");

// 1. Open-1 (P0): kf ALWAYS carries force: true
await test("1. Open-1: requestKeyframe() ALWAYS sends { t: 'kf', force: true } on need_key, gap, decode error, and manual resync", () => {
  let clock = 1000;
  const controls = [];
  class SyncDecoder {
    constructor({ output, error }) { this._out = output; this._err = error; this.state = "unconfigured"; this.decodeQueueSize = 0; }
    configure() { this.state = "configured"; }
    decode() { this.decodeQueueSize++; }
    triggerError() { this.state = "closed"; this._err(new Error("boom")); }
    close() { this.state = "closed"; }
  }
  class Chunk { constructor(i) { Object.assign(this, i); } }
  const p = new PulseVideoPipeline({
    canvas: makeFakeCanvas({ withOffscreen: false }),
    sendControl: (m) => controls.push(m),
    VideoDecoderImpl: SyncDecoder,
    EncodedVideoChunkImpl: Chunk,
    now: () => clock,
  });
  // need_key
  assert.equal(p.ingestBinary(buildFrame06({ flags: FLAG_IS_444, epoch: 1, fid: 1 })).reason, "need_key");
  assert.deepEqual(controls.at(-1), { t: "kf", force: true });
  // Cooldown suppresses non-forced
  clock += 100;
  assert.equal(p.requestKeyframe(clock, false), false);
  // Manual forced resync bypasses cooldown AND sends force: true
  assert.equal(p.requestKeyframe(clock, true), true);
  assert.deepEqual(controls.at(-1), { t: "kf", force: true });
  // Gap detection sends force: true
  assert.equal(p.ingestBinary(buildFrame06({ flags: FLAG_IS_KEY | FLAG_IS_444, epoch: 1, fid: 10 })).ok, true);
  clock += KF_COOLDOWN_MS + 10;
  assert.equal(p.ingestBinary(buildFrame06({ flags: FLAG_IS_444, epoch: 1, fid: 15 })).reason, "gap");
  assert.deepEqual(controls.at(-1), { t: "kf", force: true });
  // Decoder error sends force: true
  clock += KF_COOLDOWN_MS + 10;
  p.decoder.triggerError();
  assert.deepEqual(controls.at(-1), { t: "kf", force: true });
  assert.ok(controls.every((c) => c.t === "kf" && c.force === true));
  p.destroy();
});

// 2. Open-3 (P0): 6s dead-socket pong watchdog tears down & reconnects
await test("2. Open-3: dead-socket watchdog (default 6000 ms) tears down half-open WS & triggers reconnect backoff; pong keeps alive", async () => {
  const defaultLadder = new PulseTransportLadder({});
  assert.equal(defaultLadder.watchdogMs, 6000);
  assert.equal(DEFAULT_WATCHDOG_MS, 6000);
  defaultLadder.destroy();

  const states = [];
  const sockets = [];
  class MockWS {
    static OPEN = 1;
    constructor(url) {
      this.url = url; this.readyState = 0; this.sent = []; this.bufferedAmount = 0; this.closed = false;
      sockets.push(this);
      queueMicrotask(() => { this.readyState = 1; this.onopen?.(); });
    }
    send(d) { this.sent.push(JSON.parse(d)); }
    close() { this.closed = true; this.readyState = 3; }
  }

  // Case A: Dead silent socket -> watchdog tears down & reconnects
  const ladder = new PulseTransportLadder({
    wsUrl: "ws://127.0.0.1:18774/ws",
    watchdogMs: 60,
    backoffBaseMs: 30,
    WebTransportImpl: undefined,
    WebSocketImpl: MockWS,
    onState: (s) => states.push(s),
  });
  ladder.connect();
  await new Promise((r) => setTimeout(r, 170));
  assert.ok(sockets.length >= 2, `expected reconnect socket after watchdog, got ${sockets.length}`);
  assert.equal(sockets[0].closed, true, "dead first socket force-closed");
  assert.ok(sockets[0].sent.some((m) => m.t === "ping"), "pings were sent");
  assert.ok(states.some((s) => s.state === "reconnecting" && s.reason === "watchdog_timeout"), "watchdog_timeout reconnecting state emitted");
  ladder.destroy();

  // Case B: Pong replies keep socket alive with zero watchdog teardown
  const liveStates = [];
  const liveSockets = [];
  class LiveWS {
    static OPEN = 1;
    constructor(url) {
      this.url = url; this.readyState = 0; this.bufferedAmount = 0; this.closed = false;
      liveSockets.push(this);
      queueMicrotask(() => { this.readyState = 1; this.onopen?.(); });
    }
    send(d) {
      const m = JSON.parse(d);
      if (m.t === "ping") queueMicrotask(() => this.onmessage?.({ data: JSON.stringify({ t: "pong", ts: m.ts }) }));
    }
    close() { this.closed = true; this.readyState = 3; }
  }
  const liveLadder = new PulseTransportLadder({
    wsUrl: "ws://127.0.0.1:18774/ws",
    watchdogMs: 70,
    WebTransportImpl: undefined,
    WebSocketImpl: LiveWS,
    onState: (s) => liveStates.push(s),
  });
  liveLadder.connect();
  await new Promise((r) => setTimeout(r, 140));
  assert.equal(liveSockets.length, 1, "healthy socket stays open");
  assert.ok(!liveStates.some((s) => s.reason === "watchdog_timeout"));
  liveLadder.destroy();
});

// 3. Open-4 (P0): isConfigSupported probe + {t:"caps"} + unsupported state + main-thread fallback
await test("3. Open-4: isConfigSupported HW->no-pref->SW probe, {t:'caps'} negotiation, unsupported state & OffscreenCanvas fallback", async () => {
  const probeCalls = [];
  class SafariLikeDecoder {
    static async isConfigSupported(cfg) {
      probeCalls.push(`${cfg.codec}:${cfg.hardwareAcceleration}`);
      // Safari-like: no 4:4:4, only avc1.640028 in prefer-hardware, or software fallback
      if (cfg.codec === "avc1.640028" && cfg.hardwareAcceleration === "prefer-hardware") return { supported: true };
      if (cfg.codec === "hev1.4.10.L120.90" && cfg.hardwareAcceleration === "prefer-software") return { supported: true };
      return { supported: false };
    }
    constructor({ output }) { this._out = output; this.state = "unconfigured"; this.decodeQueueSize = 0; }
    configure(cfg) { this.cfg = cfg; this.state = "configured"; }
    decode(chunk) {
      this._out({ timestamp: chunk.timestamp, displayWidth: 1280, displayHeight: 720, close() {} });
    }
    close() { this.state = "closed"; }
  }
  class Chunk { constructor(i) { Object.assign(this, i); } }

  // Probe hvc1 -> falls through to hev1 prefer-software
  const selHevc = await selectDecoderConfig("hvc1.4.10.L120.90", SafariLikeDecoder);
  assert.equal(selHevc.ok, true);
  assert.equal(selHevc.codec, "hev1.4.10.L120.90");
  assert.equal(selHevc.accel, "prefer-software");
  assert.ok(probeCalls.indexOf("hvc1.4.10.L120.90:prefer-hardware") < probeCalls.indexOf("hev1.4.10.L120.90:prefer-software"));

  // Safari-only 4:2:0 decoder -> sends { t: "caps", h264_444: false, hevc_444: false }
  class Only420Decoder {
    static async isConfigSupported(cfg) {
      return { supported: cfg.codec === "avc1.640028" && cfg.hardwareAcceleration === "no-preference" };
    }
    constructor({ output }) { this._out = output; this.state = "unconfigured"; this.decodeQueueSize = 0; }
    configure(cfg) { this.cfg = cfg; this.state = "configured"; }
    decode(chunk) { this._out({ timestamp: chunk.timestamp, displayWidth: 1280, displayHeight: 720, close() {} }); }
    close() { this.state = "closed"; }
  }
  const capsControls = [];
  const pCaps = new PulseVideoPipeline({
    canvas: makeFakeCanvas({ withOffscreen: false }),
    sendControl: (m) => capsControls.push(m),
    VideoDecoderImpl: Only420Decoder,
    EncodedVideoChunkImpl: Chunk,
  });
  await pCaps.probeAndSendCaps();
  assert.deepEqual(capsControls, [{ t: "caps", h264_444: false, hevc_444: false }]);
  pCaps.destroy();

  // Missing VideoDecoder -> emits clean unsupported state instead of crashing
  const unsupStates = [];
  const pMissing = new PulseVideoPipeline({
    canvas: makeFakeCanvas({ withOffscreen: false }),
    VideoDecoderImpl: null,
    EncodedVideoChunkImpl: null,
    onState: (s) => unsupStates.push(s),
  });
  await pMissing.probeAndSendCaps();
  assert.equal(unsupStates.length, 1);
  assert.equal(unsupStates[0].state, "unsupported");
  assert.ok(unsupStates[0].detail.includes("VideoDecoder"));
  pMissing.destroy();

  // All codecs rejected -> emits unsupported state
  class RejectAllDecoder {
    static async isConfigSupported() { return { supported: false }; }
  }
  const unsup2 = [];
  const pRej = new PulseVideoPipeline({
    canvas: makeFakeCanvas({ withOffscreen: false }),
    VideoDecoderImpl: RejectAllDecoder,
    EncodedVideoChunkImpl: Chunk,
    onState: (s) => unsup2.push(s),
  });
  pRej.handleHello({ t: "hello", codec: "avc1.F40028", w: 1280, h: 720, fps: 60 });
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(unsup2.at(-1)?.state, "unsupported");
  assert.ok(unsup2.at(-1)?.detail.includes("avc1.F40028"));
  pRej.destroy();

  // Main-thread fallback when transferControlToOffscreen is missing!
  const directCanvas = makeFakeCanvas({ withOffscreen: false });
  const wsSent = [];
  let activeWs = null;
  class DirectWS {
    static OPEN = 1;
    constructor(url) {
      this.url = url; this.readyState = 0; this.bufferedAmount = 0; activeWs = this;
      queueMicrotask(() => { this.readyState = 1; this.onopen?.(); });
    }
    send(d) { wsSent.push(JSON.parse(d)); }
    close() { this.readyState = 3; }
  }
  const directRafs = [];
  let directPainted = 0;
  const directCli = new PulseVideoClient({
    canvas: directCanvas,
    wsUrl: "ws://127.0.0.1:18774/ws",
    token: "tok123",
    WebSocketImpl: DirectWS,
    WebTransportImpl: undefined,
    VideoDecoderImpl: Only420Decoder,
    EncodedVideoChunkImpl: Chunk,
    requestAnimationFrameImpl: (cb) => { directRafs.push(cb); return directRafs.length; },
    onFramePainted: () => { directPainted++; },
    barcodeDetect: false,
  });
  assert.equal(directCli.usingWorker, false, "fell back to main-thread pipeline");
  assert.equal(directCli.wsUrl, "ws://127.0.0.1:18774/ws?token=tok123", "token propagated cleanly");
  directCli.connect();
  await new Promise((r) => setTimeout(r, 25));
  assert.ok(wsSent.some((m) => m.t === "caps" && m.h264_444 === false && m.hevc_444 === false), "caps sent over main-thread fallback");
  activeWs.onmessage({ data: JSON.stringify({ t: "hello", codec: "avc1.640028", chroma: "420", w: 1280, h: 720, fps: 60 }) });
  await new Promise((r) => setTimeout(r, 20));
  activeWs.onmessage({ data: buildFrame06({ flags: FLAG_IS_KEY, epoch: 1, fid: 1 }) });
  for (const cb of directRafs.splice(0)) cb();
  assert.equal(directPainted, 1, "frame decoded and painted on main-thread <canvas>");
  assert.equal(directCanvas._draws.length, 1);
  directCli.destroy();
});

// 4. Div-2 + Open-10 + Partial-7: Canonical 20-byte 0x04 audio + 48kHz AudioContext + muted default + Safari interrupted + reconnect reset
await test("4. Div-2/Open-10/Partial-7: 20-byte 0x04 PCM16+Opus, 48kHz AudioContext, muted default, Safari interrupted, reconnect reset", async () => {
  const pcm = new Int16Array(960 * 2);
  for (let i = 0; i < pcm.length; i++) pcm[i] = i % 2 === 0 ? 16384 : -16384;
  const pcmBuf = buildAudio04({ codec: AUDIO_CODEC_PCM16, sampleRate: 48000, seq: 7, payload: new Uint8Array(pcm.buffer) });
  const opusBuf = buildAudio04({ codec: AUDIO_CODEC_OPUS, sampleRate: 48000, seq: 8, payload: new Uint8Array([0xfc, 1, 2, 3]) });
  const pPcm = parseAudioPacket04(pcmBuf);
  const pOpus = parseAudioPacket04(opusBuf);
  assert.equal(pPcm.codec, 1); assert.equal(pPcm.sampleRate, 48000); assert.equal(pPcm.byteOffset, 20);
  assert.equal(pOpus.codec, 2); assert.equal(pOpus.byteLength, 4);

  let ctxOpts = null, resumedCount = 0, workletMsgs = [];
  let ctxInstance = null;
  class MockAudioContext {
    constructor(opts) {
      ctxOpts = opts; ctxInstance = this;
      this.state = "running"; this.currentTime = 1.0; this.destination = {}; this._listeners = new Map();
      this.audioWorklet = { addModule: async () => {} };
    }
    addEventListener(t, fn) { this._listeners.set(t, fn); }
    removeEventListener(t) { this._listeners.delete(t); }
    resume() { resumedCount++; this.state = "running"; return Promise.resolve(); }
    close() { this.state = "closed"; }
  }
  class MockWorkletNode {
    constructor() { this.port = { postMessage: (m) => workletMsgs.push(m), onmessage: null }; }
    connect() {}
    disconnect() {}
  }
  let opusClosed = false;
  class MockEncodedAudioChunk { constructor(i) { Object.assign(this, i); } }
  class MockAudioDecoder {
    constructor({ output }) { this._out = output; this.state = "unconfigured"; }
    configure(c) { this.cfg = c; this.state = "configured"; }
    decode() {
      this._out({ numberOfChannels: 2, numberOfFrames: 960, sampleRate: 48000, copyTo(d) { d.fill(0.2); }, close() { opusClosed = true; } });
    }
    close() { this.state = "closed"; }
  }

  const player = new AudioPlayer({
    AudioContextImpl: MockAudioContext,
    AudioWorkletNodeImpl: MockWorkletNode,
    AudioDecoderImpl: MockAudioDecoder,
    EncodedAudioChunkImpl: MockEncodedAudioChunk,
  });
  assert.equal(player.isMuted(), true, "AudioPlayer defaults to muted: true");
  assert.equal(player.enqueue(pPcm), false, "ignores packets while muted");

  // Unmute triggers unlock + AudioContext({ sampleRate: 48000, latencyHint: 'interactive' })
  player.setMuted(false);
  assert.deepEqual(ctxOpts, { sampleRate: 48000, latencyHint: "interactive" });
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(player.usingWorklet, true);

  assert.equal(player.enqueue(pPcm), true);
  assert.equal(player.enqueue(pOpus), true);
  assert.equal(opusClosed, true, "Opus AudioData closed");
  assert.ok(workletMsgs.some((m) => m.type === "pcm16" && m.sampleRate === 48000));
  assert.ok(workletMsgs.some((m) => m.type === "f32" && m.sampleRate === 48000));

  // Safari interrupted statechange -> resets worklet & attempts resume
  workletMsgs = [];
  ctxInstance.state = "interrupted";
  ctxInstance._listeners.get("statechange")();
  assert.ok(workletMsgs.some((m) => m.type === "reset"), "Safari interrupted resets worklet ring");
  assert.equal(resumedCount, 1, "Safari interrupted triggers ctx.resume()");

  // Reconnect reset on PulseVideoClient resets worklet ring
  workletMsgs = [];
  let mockWorker = null;
  class W { constructor() { mockWorker = this; } postMessage() {} terminate() {} }
  const cli = new PulseVideoClient({
    canvas: makeFakeCanvas(),
    wsUrl: "ws://127.0.0.1/ws",
    WorkerImpl: W,
    audioOptions: { AudioContextImpl: MockAudioContext, AudioWorkletNodeImpl: MockWorkletNode },
  });
  assert.equal(cli.isMuted(), true, "PulseVideoClient defaults to muted: true");
  cli.setMuted(false);
  await new Promise((r) => setTimeout(r, 15));
  workletMsgs = [];
  mockWorker.onmessage({ data: { type: "state", state: "connected", transport: "ws" } });
  mockWorker.onmessage({ data: { type: "state", state: "reconnecting", transport: "ws" } });
  assert.ok(workletMsgs.some((m) => m.type === "reset"), "reconnect posts { type: 'reset' } to worklet");
  cli.destroy();
  player.destroy();
});

// 5. Worklet 48 kHz -> 44.1 kHz resampling (no pitch drift / trim spikes)
await test("5. AudioWorklet 48 kHz -> 44.1 kHz linear resampling preserves 440 Hz pitch with zero trim drops + clean reset", () => {
  const workletSrc = fs.readFileSync(path.join(__dirname, "pulse-audio-worklet.js"), "utf8");
  let ProcessorClass = null;
  const sandbox = {
    sampleRate: 44100,
    Float32Array, Int16Array, Array, Math,
    AudioWorkletProcessor: class {
      constructor() { this.port = { onmessage: null, postMessage: (m) => { sandbox._stats.push(m); } }; }
    },
    registerProcessor: (name, cls) => { assert.equal(name, "pulse-audio-processor"); ProcessorClass = cls; },
    _stats: [],
  };
  vm.runInNewContext(workletSrc, sandbox);
  assert.ok(ProcessorClass, "registered pulse-audio-processor");

  const proc = new ProcessorClass();
  const inRate = 48000, outRate = 44100, freq = 440;
  const pktFrames = 960; // 20ms at 48kHz
  let inSample = 0;
  const outSamples = [];

  // Stream 1.0s of 440Hz sine at 48kHz while draining at 44.1kHz (~345 quanta * 128 = 44160 samples)
  let outQuota = 0;
  for (let pkt = 0; pkt < 50; pkt++) {
    const pcm = new Int16Array(pktFrames * 2);
    for (let i = 0; i < pktFrames; i++) {
      const s = Math.round(Math.sin((2 * Math.PI * freq * inSample++) / inRate) * 20000);
      pcm[i * 2] = s; pcm[i * 2 + 1] = s;
    }
    proc.port.onmessage({ data: { type: "pcm16", buffer: pcm.buffer, byteOffset: 0, byteLength: pcm.byteLength, channels: 2, sampleRate: inRate } });
    outQuota += (pktFrames * outRate) / inRate; // 882 samples per 20ms
    while (outQuota >= 128) {
      const outL = new Float32Array(128), outR = new Float32Array(128);
      proc.process([], [[outL, outR]]);
      for (let k = 0; k < 128; k++) outSamples.push(outL[k]);
      outQuota -= 128;
    }
  }

  assert.equal(proc._trimDrops, 0, `expected 0 trim drops at 44.1 kHz, got ${proc._trimDrops}`);

  // Measure pitch via positive-going zero crossings in steady-state window [5000..40000]
  let crossings = 0, firstCross = -1, lastCross = -1;
  for (let i = 5000; i < 40000; i++) {
    if (outSamples[i - 1] <= 0 && outSamples[i] > 0) {
      if (firstCross < 0) firstCross = i;
      lastCross = i;
      crossings++;
    }
  }
  const measuredHz = ((crossings - 1) * outRate) / (lastCross - firstCross);
  assert.ok(Math.abs(measuredHz - 440) < 2.0, `expected ~440 Hz at 44.1 kHz output, got ${measuredHz.toFixed(2)} Hz`);

  // Reset empties ring cleanly
  proc.port.onmessage({ data: { type: "reset" } });
  assert.equal(proc._buffered, 0);
  assert.equal(sandbox._stats.at(-1).audioBufferMs, 0);
});

// 6. Open-5 + Partial-3 + Open-9: pointer capture, window.blur, e.code shifted keyup, F1..F12, Cmd+V no Meta leak, copy/paste
await test("6. Open-5/Partial-3/Open-9: setPointerCapture, window.blur, Shift+a e.code keyup, F1..F12, Cmd+V no Meta leak, copy", () => {
  // Verify complete F1..F12 + modifier/nav keysym map
  for (let i = 1; i <= 12; i++) assert.equal(mapKeysym(`F${i}`), 0xffbd + i);
  assert.equal(mapKeysym("Insert"), 0xff63);
  assert.equal(mapKeysym("CapsLock"), 0xffe5);
  assert.equal(mapKeysym("Meta"), 0xffeb);

  const canvas = makeFakeCanvas();
  const winListeners = new Map();
  const mockWin = { addEventListener: (t, fn) => winListeners.set(t, fn), removeEventListener: (t) => winListeners.delete(t) };
  const posted = [];
  let mockWorker = null;
  class W { constructor() { mockWorker = this; } postMessage(m) { posted.push(m); } terminate() {} }

  const cli = new PulseVideoClient({
    canvas, wsUrl: "ws://127.0.0.1/ws", WorkerImpl: W, windowImpl: mockWin, isMac: true,
    requestAnimationFrameImpl: null, pauseWhenHidden: false,
  });

  // Pointer capture on pointerdown / release on pointerup & pointercancel
  canvas._listeners.get("pointerdown")({ pointerId: 7, button: 0, clientX: 640, clientY: 360 });
  assert.equal(canvas._captured.has(7), true, "pointer captured on pointerdown");
  canvas._listeners.get("pointerup")({ pointerId: 7, button: 0, clientX: 640, clientY: 360 });
  assert.equal(canvas._captured.has(7), false, "pointer released on pointerup");

  // Shift+1 -> release Shift -> release 1 (e.key changes from "!" to "1") -> keyup MUST release "!" (0x21)
  posted.length = 0;
  canvas._listeners.get("keydown")({ code: "ShiftLeft", key: "Shift", preventDefault() {} });
  canvas._listeners.get("keydown")({ code: "Digit1", key: "!", shiftKey: true, preventDefault() {} });
  canvas._listeners.get("keyup")({ code: "ShiftLeft", key: "Shift", preventDefault() {} });
  canvas._listeners.get("keyup")({ code: "Digit1", key: "1", shiftKey: false, preventDefault() {} });
  const keyEvs = posted.filter((m) => m.type === "input" && m.event.t === "k").map((m) => m.event);
  assert.deepEqual(keyEvs, [
    { t: "k", ks: 0xffe1, d: true },
    { t: "k", ks: 0x21, d: true },
    { t: "k", ks: 0xffe1, d: false },
    { t: "k", ks: 0x21, d: false },
  ], "shifted keyup releases exact keysym from keydown");

  // Cmd+V on macOS: ZERO Meta or v key events leaked, preventDefault NOT called on v
  posted.length = 0;
  let vPrevented = false;
  canvas._listeners.get("keydown")({ code: "MetaLeft", key: "Meta", metaKey: true, preventDefault() {} });
  canvas._listeners.get("keydown")({ code: "KeyV", key: "v", metaKey: true, preventDefault() { vPrevented = true; } });
  canvas._listeners.get("keyup")({ code: "KeyV", key: "v", metaKey: true, preventDefault() {} });
  canvas._listeners.get("keyup")({ code: "MetaLeft", key: "Meta", metaKey: false, preventDefault() {} });
  assert.equal(vPrevented, false, "Cmd+V allows native DOM paste event");
  assert.equal(posted.filter((m) => m.type === "input" && m.event.t === "k").length, 0, "zero Meta/v leaked on Cmd+V");

  // Holding key + window.blur releases held keys AND sends { t: "release" }
  posted.length = 0;
  canvas._listeners.get("keydown")({ code: "KeyA", key: "a", preventDefault() {} });
  winListeners.get("blur")();
  const blurEvs = posted.filter((m) => m.type === "input").map((m) => m.event);
  assert.deepEqual(blurEvs, [
    { t: "k", ks: 0x61, d: true },
    { t: "k", ks: 0x61, d: false },
    { t: "release" },
  ]);

  // Remote clip + copy event populates clipboardData
  mockWorker.onmessage({ data: { type: "clip", text: "from-remote" } });
  let copied = "";
  canvas._listeners.get("copy")({ preventDefault() {}, clipboardData: { setData: (_t, v) => { copied = v; } } });
  assert.equal(copied, "from-remote");

  cli.destroy();
  assert.equal(winListeners.size, 0, "window listeners cleaned up on destroy");
});

// 7. Open-7: Wheel rAF coalescing + deltaMode === 2 (DOM_DELTA_PAGE -> 400 px)
await test("7. Open-7: wheel coalesces per rAF frame and scales DOM_DELTA_PAGE (deltaMode === 2) by 400 px", () => {
  const canvas = makeFakeCanvas();
  const posted = [];
  const rafs = [];
  class W { postMessage(m) { posted.push(m); } terminate() {} }
  const cli = new PulseVideoClient({
    canvas, wsUrl: "ws://127.0.0.1/ws", WorkerImpl: W,
    requestAnimationFrameImpl: (cb) => { rafs.push(cb); return rafs.length; },
    cancelAnimationFrameImpl: () => {},
    pauseWhenHidden: false,
  });

  // Fire 5 rapid wheel events in the same animation frame
  for (let i = 0; i < 5; i++) {
    canvas._listeners.get("wheel")({ preventDefault() {}, deltaMode: 0, deltaX: 2, deltaY: 10, clientX: 640, clientY: 360 });
  }
  assert.equal(posted.filter((m) => m.type === "input" && m.event.t === "wp").length, 0, "queued until rAF");
  assert.equal(rafs.length, 1, "single rAF scheduled");
  rafs.shift()();
  const wps = posted.filter((m) => m.type === "input" && m.event.t === "wp").map((m) => m.event);
  assert.equal(wps.length, 1, "5 wheel events coalesced into 1 wp message");
  assert.deepEqual(wps[0], { t: "wp", x: 0.5, y: 0.5, dx: 10, dy: 50 });

  // deltaMode === 2 (DOM_DELTA_PAGE) -> 400 px
  posted.length = 0;
  canvas._listeners.get("wheel")({ preventDefault() {}, deltaMode: 2, deltaX: 0, deltaY: 1, clientX: 640, clientY: 360 });
  rafs.shift()();
  const wpPage = posted.filter((m) => m.type === "input" && m.event.t === "wp").map((m) => m.event);
  assert.deepEqual(wpPage[0], { t: "wp", x: 0.5, y: 0.5, dx: 0, dy: 400 });
  cli.destroy();
});

// 8. Open-8: visibilitychange pause + forced-IDR resume
await test("8. Open-8: visibilitychange releases keys + sends pause on hidden, resume + forced-IDR kf on visible", async () => {
  const canvas = makeFakeCanvas({ withOffscreen: false });
  const docListeners = new Map();
  const mockDoc = { hidden: false, addEventListener: (t, fn) => docListeners.set(t, fn), removeEventListener: (t) => docListeners.delete(t) };
  const sent = [];
  class MockWS {
    static OPEN = 1;
    constructor() { this.readyState = 0; this.bufferedAmount = 0; queueMicrotask(() => { this.readyState = 1; this.onopen?.(); }); }
    send(d) { sent.push(JSON.parse(d)); }
    close() { this.readyState = 3; }
  }
  const cli = new PulseVideoClient({
    canvas, wsUrl: "ws://127.0.0.1/ws", WebSocketImpl: MockWS, WebTransportImpl: undefined,
    documentImpl: mockDoc, VideoDecoderImpl: null, EncodedVideoChunkImpl: null, barcodeDetect: false,
  });
  cli.connect();
  await new Promise((r) => setTimeout(r, 20));
  sent.length = 0;

  // Hold key, then hide tab
  canvas._listeners.get("keydown")({ code: "KeyW", key: "w", preventDefault() {} });
  mockDoc.hidden = true;
  docListeners.get("visibilitychange")();
  assert.ok(sent.some((m) => m.t === "k" && m.ks === 0x77 && m.d === false), "held key released on hidden");
  assert.ok(sent.some((m) => m.t === "release"), "release sent on hidden");
  assert.ok(sent.some((m) => m.t === "pause"), "pause sent on hidden");

  // Show tab again -> resume + forced IDR kf
  sent.length = 0;
  mockDoc.hidden = false;
  docListeners.get("visibilitychange")();
  assert.ok(sent.some((m) => m.t === "resume"), "resume sent on visible");
  assert.ok(sent.some((m) => m.t === "kf" && m.force === true), "forced IDR kf sent on visible");

  cli.destroy();
  assert.equal(docListeners.size, 0, "visibilitychange listener removed on destroy");
});

// 9. Partial-2: Final resting pointer flush on bufferedAmount > 4096
await test("9. Partial-2: final resting pointer coordinate flushes once ws.bufferedAmount drains", async () => {
  let sock = null;
  class BackpressureWS {
    static OPEN = 1;
    constructor() { this.readyState = 0; this.bufferedAmount = 8192; this.sent = []; sock = this; queueMicrotask(() => { this.readyState = 1; this.onopen?.(); }); }
    send(d) { this.sent.push(JSON.parse(d)); }
    close() { this.readyState = 3; }
  }
  const ladder = new PulseTransportLadder({ wsUrl: "ws://127.0.0.1/ws", WebTransportImpl: undefined, WebSocketImpl: BackpressureWS });
  ladder.connect();
  await new Promise((r) => setTimeout(r, 15));
  sock.sent.length = 0;

  // Rapid moves while backpressured -> none sent immediately
  assert.equal(ladder.sendControl({ t: "m", x: 0.1, y: 0.2 }), false);
  assert.equal(ladder.sendControl({ t: "m", x: 0.4, y: 0.5 }), false);
  assert.equal(ladder.sendControl({ t: "m", x: 0.91, y: 0.82 }), false);
  assert.equal(sock.sent.length, 0);

  // Buffer drains -> timer flushes ONLY final resting coordinate (0.91, 0.82)
  sock.bufferedAmount = 0;
  await new Promise((r) => setTimeout(r, 40));
  const moves = sock.sent.filter((m) => m.t === "m");
  assert.deepEqual(moves, [{ t: "m", x: 0.91, y: 0.82 }]);
  ladder.destroy();
});

// 10. Open-12: Safe zero-copy buffer guard on sliced Uint8Array views
await test("10. Open-12: zero-copy transfer only when view owns whole ArrayBuffer; sliced views copy safely", () => {
  const wholeAudio = buildAudio04({ seq: 1, payload: new Uint8Array(64).fill(0x33) });
  const paWhole = parseAudioPacket04(wholeAudio);
  assert.equal(paWhole.zeroCopy, true);
  assert.equal(paWhole.buffer, wholeAudio);
  assert.equal(paWhole.byteOffset, HEADER_SIZE_04);

  // Embedded inside a larger parent ArrayBuffer -> MUST slice instead of transferring parent
  const parent = new Uint8Array(256).fill(0xee);
  parent.set(new Uint8Array(wholeAudio), 16);
  const slicedView = parent.subarray(16, 16 + wholeAudio.byteLength);
  const paSliced = parseAudioPacket04(slicedView);
  assert.equal(paSliced.zeroCopy, false);
  assert.notEqual(paSliced.buffer, parent.buffer);
  assert.equal(paSliced.byteOffset, 0);
  assert.equal(paSliced.byteLength, 64);
  assert.equal(new Uint8Array(paSliced.buffer)[0], 0x33);

  // Same for 0x09 cursor packet
  const wholeCur = buildCursor09({ w: 2, h: 2, hotX: 1, hotY: 1, withPixels: true });
  const pcWhole = parseCursorPacket09(wholeCur);
  assert.equal(pcWhole.zeroCopy, true);
  assert.equal(pcWhole.buffer, wholeCur);

  const curParent = new Uint8Array(128);
  curParent.set(new Uint8Array(wholeCur), 8);
  const pcSliced = parseCursorPacket09(curParent.subarray(8, 8 + wholeCur.byteLength));
  assert.equal(pcSliced.zeroCopy, false);
  assert.notEqual(pcSliced.buffer, curParent.buffer);
  assert.equal(pcSliced.byteOffset, 0);
  assert.equal(pcSliced.byteLength, 16);
});

// 11. Partial-6: Single deterministic WebTransport bidi control stream
await test("11. Partial-6: prefers server-opened WT bidi stream (0 createBidirectionalStream calls); falls back only after timeout", async () => {
  const hashBytes = new Uint8Array(32).fill(7);

  // Case A: Server opens bidi stream immediately -> client NEVER calls createBidirectionalStream()
  {
    let clientCreateCalls = 0;
    const written1 = [], written2 = [];
    const bidi1 = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write(b) { written1.push(new TextDecoder().decode(b)); } }) } };
    const bidi2 = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write(b) { written2.push(new TextDecoder().decode(b)); } }) } };
    class ServerBidiWT {
      constructor() {
        this.ready = Promise.resolve(); this.closed = new Promise(() => {});
        this.incomingBidirectionalStreams = makeReadable([bidi1, bidi2], { hangAfter: true });
        this.incomingUnidirectionalStreams = makeReadable([], { hangAfter: true });
        this.datagrams = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write() {} }) } };
      }
      createBidirectionalStream() { clientCreateCalls++; return Promise.resolve(bidi2); }
      close() {}
    }
    const l = new PulseTransportLadder({
      wtUrl: "https://127.0.0.1:18774/wt", wtCertHash: hashBytes, wtBidiFallbackMs: 40,
      WebTransportImpl: ServerBidiWT, WebSocketImpl: undefined,
    });
    l.connect();
    await new Promise((r) => setTimeout(r, 80));
    l.sendControl({ t: "kf", force: true });
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(clientCreateCalls, 0, "zero client createBidirectionalStream calls when server opens bidi");
    assert.ok(written1.some((s) => s.includes('"t":"kf"')), "writes go to first server bidi stream");
    assert.equal(written2.length, 0, "duplicate second bidi stream ignored");
    l.destroy();
  }

  // Case B: Server does NOT open bidi stream -> client creates exactly one after wtBidiFallbackMs
  {
    let clientCreateCalls = 0;
    const clientWritten = [];
    const clientBidi = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write(b) { clientWritten.push(new TextDecoder().decode(b)); } }) } };
    class NoServerBidiWT {
      constructor() {
        this.ready = Promise.resolve(); this.closed = new Promise(() => {});
        this.incomingBidirectionalStreams = makeReadable([], { hangAfter: true });
        this.incomingUnidirectionalStreams = makeReadable([], { hangAfter: true });
        this.datagrams = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write() {} }) } };
      }
      createBidirectionalStream() { clientCreateCalls++; return Promise.resolve(clientBidi); }
      close() {}
    }
    const l = new PulseTransportLadder({
      wtUrl: "https://127.0.0.1:18774/wt", wtCertHash: hashBytes, wtBidiFallbackMs: 30,
      WebTransportImpl: NoServerBidiWT, WebSocketImpl: undefined,
    });
    l.connect();
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(clientCreateCalls, 1, "fallback creates exactly 1 client bidi stream");
    assert.ok(clientWritten.some((s) => s.includes('"t":"ping"')), "buffered control flushed on fallback bidi");
    l.destroy();
  }
});

// 12. <pulse-viewer> Web Component registration, lifecycle, methods, and CustomEvents
await test("12. <pulse-viewer> Web Component registration, attributes, CustomEvents, token forwarding & clean destroy", async () => {
  const regMap = new Map();
  const mockRegistry = { define: (n, c) => regMap.set(n, c), get: (n) => regMap.get(n) };
  assert.equal(registerPulseViewer(mockRegistry), true);
  assert.equal(regMap.get("pulse-viewer"), PulseViewerElement);
  assert.equal(registerPulseViewer(mockRegistry), false, "idempotent registration");

  const attrs = new Map([
    ["ws-url", "ws://127.0.0.1:18774/ws"],
    ["wt-cert-hash-url", "/wt-cert-hash"],
    ["token", "secret42"],
    ["muted", "true"],
    ["auto-resize", "false"],
    ["auto-connect", "false"],
  ]);
  const events = [];
  const fakeCanvas = makeFakeCanvas({ withOffscreen: false });
  const el = new PulseViewerElement();
  el._canvas = fakeCanvas;
  el._banner = { classList: { add() {}, remove() {} } };
  el._bannerText = { textContent: "" };
  el.hasAttribute = (k) => attrs.has(k);
  el.getAttribute = (k) => attrs.get(k) ?? null;
  el.dispatchEvent = (ev) => events.push(ev);

  const origCustomEvent = globalThis.CustomEvent;
  globalThis.CustomEvent = class { constructor(type, init) { this.type = type; this.detail = init?.detail; } };
  try {
    const wsSent = [];
    class ViewerWS {
      static OPEN = 1;
      constructor(url) { this.url = url; this.readyState = 0; this.bufferedAmount = 0; queueMicrotask(() => { this.readyState = 1; this.onopen?.(); }); }
      send(d) { wsSent.push(JSON.parse(d)); }
      close() { this.readyState = 3; }
    }
    el._createClient({ WebSocketImpl: ViewerWS, WebTransportImpl: undefined, VideoDecoderImpl: null, EncodedVideoChunkImpl: null, pauseWhenHidden: false });
    assert.equal(el._client.wsUrl, "ws://127.0.0.1:18774/ws?token=secret42");
    assert.equal(el._client.wtCertHashUrl, "/wt-cert-hash?token=secret42");
    assert.equal(el._client.autoResize, false);
    assert.equal(el.isMuted(), true);

    el.connect();
    await new Promise((r) => setTimeout(r, 25));
    assert.ok(events.some((e) => e.type === "pulse-state" && e.detail.state === "connected"));
    assert.ok(events.some((e) => e.type === "pulse-error" && e.detail.state === "unsupported"));
    el.requestKeyframe();
    assert.ok(wsSent.some((m) => m.t === "kf" && m.force === true));
    assert.ok(el.getStats() && typeof el.getStats().state === "string");
    el.disconnect();
    el.disconnectedCallback();
    assert.equal(el._client, null, "client cleaned up on disconnectedCallback");
  } finally {
    globalThis.CustomEvent = origCustomEvent;
  }
});

// 13. Worker line count <= 420, zero Blood pixel codec, syntax check, safe defaults & index.html checks
await test("13. Line budget (<= 420), zero Blood pixel codec, syntax check, safe defaults & index.html parity", () => {
  for (const file of ["pulse-video-worker.js", "pulse-video-client.js", "pulse-audio-worklet.js", "pulse-viewer.js", "test-sdk.mjs"]) {
    execFileSync(process.execPath, ["--check", path.join(__dirname, file)], { stdio: "pipe" });
  }
  const workerSrc = fs.readFileSync(path.join(__dirname, "pulse-video-worker.js"), "utf8");
  const clientSrc = fs.readFileSync(path.join(__dirname, "pulse-video-client.js"), "utf8");
  const htmlSrc = fs.readFileSync(path.join(__dirname, "index.html"), "utf8");

  const workerLines = workerSrc.trimEnd().split("\n").length;
  assert.ok(workerLines <= 420, `worker line count ${workerLines} exceeds 420`);
  assert.ok(!/pulse\.wasm|blood_decode|blood_frame|blood_pixel/i.test(workerSrc), "worker has zero Blood pixel codec");
  assert.ok(!/WebAssembly|pulse\.wasm|blood_decode|blood_frame|blood_pixel/i.test(clientSrc), "client has zero WASM/Blood pixel codec");

  // Verify index.html token forwarding, HUD controls, unsupported banner & dual global stats
  assert.ok(htmlSrc.includes('withTok("/pulse-video-client.js")'), "index.html forwards token on client import");
  assert.ok(htmlSrc.includes('withTok("/pulse-video-worker.js")'), "index.html forwards token on workerUrl");
  assert.ok(htmlSrc.includes('withTok("/pulse-audio-worklet.js")'), "index.html forwards token on workletUrl");
  assert.ok(htmlSrc.includes('withTok("/pulse-fec.wasm")'), "index.html forwards token on fecWasmUrl");
  assert.ok(htmlSrc.includes('withTok("/clipboard")'), "index.html forwards token on /clipboard");
  assert.ok(htmlSrc.includes("window.__pulseStats") && htmlSrc.includes("window.__pulseGpuSnapshot"), "exposes both __pulseStats and __pulseGpuSnapshot");
  assert.ok(htmlSrc.includes("Browser Unsupported"), "has clean unsupported-browser overlay");

  // Verify safe defaults on PulseVideoClient + preserved exports
  assert.equal(typeof loadOptionalFecWasm, "function");
  assert.equal(typeof parseCertHash, "function");
  assert.equal(typeof CauchyFecReassembler, "function");
  assert.equal(typeof LocalKeyEcho, "function");
  assert.equal(typeof normPt, "function");
  assert.equal(typeof appendToken, "function");
  assert.equal(typeof decodeBarcodeRGBA, "function");
  assert.equal(appendToken("/ws", "abc"), "/ws?token=abc");
  assert.equal(appendToken("/ws?x=1", "abc"), "/ws?x=1&token=abc");
  assert.equal(appendToken("/ws?token=old", "abc"), "/ws?token=old");

  class NoopWorker { postMessage() {} terminate() {} }
  const cli = new PulseVideoClient({ canvas: makeFakeCanvas(), wsUrl: "ws://127.0.0.1/ws", WorkerImpl: NoopWorker, pauseWhenHidden: false });
  assert.equal(cli.scrollTimewarp, false, "scrollTimewarp defaults false");
  assert.equal(cli.localEcho, false, "localEcho defaults false");
  assert.equal(cli.autoResize, false, "autoResize defaults false");
  assert.equal(cli.isMuted(), true, "muted defaults true");
  cli.destroy();

  // Verify web/package.json exports and files include pulse-fec.wasm
  const pkg = JSON.parse(fs.readFileSync(path.join(__dirname, "package.json"), "utf8"));
  assert.equal(pkg.exports["./fec.wasm"], "./pulse-fec.wasm");
  assert.ok(pkg.files.includes("pulse-fec.wasm"));
  assert.ok(htmlSrc.includes("safeOverrideUrl"), "index.html validates ?ws= and ?wt= overrides");
});

// 14. Regression: Bug #1 unsupported->connected recovery, P0 #3 FEC origLen OOM guard, P2 #24 WASM leak/trap, P0 #4 late server bidi, P0 #2 token exfil, P1 #20 viewer dynamic attrs
await test("14. Regressions: Bug #1 recovery, 0x53 origLen OOM guard, WASM trap/leak, WT late server bidi, cross-origin token guard & viewer attrs", async () => {
  // Bug #1: unsupported -> connected recovery when server downgrades codec
  class Only420Dec {
    static async isConfigSupported(cfg) {
      return { supported: cfg.codec === "avc1.640028" };
    }
    constructor({ output }) { this._out = output; this.state = "unconfigured"; this.decodeQueueSize = 0; }
    configure(cfg) { this.cfg = cfg; this.state = "configured"; }
    decode() {}
    close() { this.state = "closed"; }
  }
  class DummyChunk { constructor(i) { Object.assign(this, i); } }
  const states = [];
  const p = new PulseVideoPipeline({
    canvas: makeFakeCanvas({ withOffscreen: false }),
    VideoDecoderImpl: Only420Dec,
    EncodedVideoChunkImpl: DummyChunk,
    onState: (s) => states.push(s),
  });
  p.setState("connected");
  p.handleHello({ t: "hello", codec: "avc1.F40028", chroma: "444", w: 1280, h: 720, fps: 60 });
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(p.state, "unsupported");
  assert.equal(states.at(-1)?.state, "unsupported");
  p.handleHello({ t: "hello", codec: "avc1.640028", chroma: "420", w: 1280, h: 720, fps: 60 });
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(p.state, "connected", "restores connected state after codec downgrade succeeds");
  assert.equal(p.lastError, "");
  assert.deepEqual(states.at(-1), { state: "connected", transport: "ws", codec: "avc1.640028", detail: "" });
  p.destroy();

  // P0 #3: 0x53 FEC origLen OOM, mismatch & totalRecovered guards
  function buildFec53({ k = 2, m = 1, shardIdx = 0, shardLen = 16, epoch = 1, frameId = 1, origLen = 24, payload = new Uint8Array(shardLen).fill(0x41) } = {}) {
    const buf = new Uint8Array(HEADER_SIZE_53 + payload.byteLength);
    const dv = new DataView(buf.buffer);
    buf[0] = MAGIC_FEC_53; buf[1] = shardIdx >= k ? FEC_FLAG_PARITY : 0;
    buf[2] = k; buf[3] = m; buf[4] = shardIdx; buf[5] = 0;
    dv.setUint16(6, shardLen, true);
    dv.setUint32(8, epoch, true);
    dv.setUint32(12, frameId, true);
    dv.setUint32(16, origLen, true);
    buf.set(payload, HEADER_SIZE_53);
    return buf;
  }
  const fec = new CauchyFecReassembler();
  assert.equal(fec.ingest(buildFec53({ frameId: 1, origLen: 0 })), null, "rejects origLen === 0");
  assert.equal(fec.ingest(buildFec53({ frameId: 2, origLen: 16777217 })), null, "rejects origLen > 16 MiB");
  assert.equal(fec.ingest(buildFec53({ frameId: 3, origLen: 0xffffffff })), null, "rejects 4 GiB origLen");
  assert.equal(fec._inflight.size, 0, "rejected OOM shards never allocate inflight entries");
  // Mismatched origLen on second shard
  assert.equal(fec.ingest(buildFec53({ frameId: 4, shardIdx: 0, origLen: 24 })), null);
  assert.equal(fec.ingest(buildFec53({ frameId: 4, shardIdx: 1, origLen: 20 })), null, "rejects mismatched origLen");
  // origLen > totalRecovered (k*shardLen = 32 < 100)
  assert.equal(fec.ingest(buildFec53({ frameId: 5, shardIdx: 0, shardLen: 16, origLen: 100 })), null);
  assert.equal(fec.ingest(buildFec53({ frameId: 5, shardIdx: 1, shardLen: 16, origLen: 100 })), null, "rejects origLen > totalRecovered");
  assert.equal(fec._inflight.has("1:5"), false, "cleans up inflight entry when origLen > totalRecovered");

  // P2 #24: WASM alloc leak prevention & trap discard
  const freed = [];
  let allocCalls = 0;
  const trappedWasm = {
    memory: { buffer: new ArrayBuffer(65536) },
    blood_alloc: () => {
      allocCalls++;
      if (allocCalls === 1) return 1024;
      throw new Error("wasm_oom_trap");
    },
    blood_free: (ptr, sz) => freed.push([ptr, sz]),
    pulse_cauchy_recover: () => 0,
  };
  const fecWasmTest = new CauchyFecReassembler({ fecWasm: trappedWasm });
  const rawFrame = new Uint8Array(32);
  for (let i = 0; i < rawFrame.length; i++) rawFrame[i] = i + 1;
  const { parity, shardLen } = cauchyEncodeParity(rawFrame, 2, 1);
  // Drop data shard 0, send data shard 1 + parity shard 0 to force recovery through trapped WASM
  assert.equal(fecWasmTest.ingest(buildFec53({ frameId: 10, k: 2, m: 1, shardIdx: 1, shardLen, origLen: 32, payload: rawFrame.subarray(shardLen) })), null);
  const rec = fecWasmTest.ingest(buildFec53({ frameId: 10, k: 2, m: 1, shardIdx: 2, shardLen, origLen: 32, payload: parity }));
  assert.ok(rec, "recovers via JS fallback after WASM trap");
  assert.equal(rec.usedWasm, false);
  assert.deepEqual(rec.frame, rawFrame);
  assert.deepEqual(freed, [[1024, 3 * shardLen]], "frees inP when outP alloc throws");
  assert.equal(fecWasmTest.fecWasm, null, "discards trapped WASM instance");

  // P0 #4: wtBidiFallbackMs default is 1500 & late server bidi is adopted after fallback
  const defL = new PulseTransportLadder({});
  assert.equal(defL.wtBidiFallbackMs, 1500);
  defL.destroy();
  {
    let pushServerBidi = null;
    const clientWritten = [], serverWritten = [], receivedCtrl = [];
    const clientBidi = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write(b) { clientWritten.push(new TextDecoder().decode(b)); } }) } };
    const serverBidi = {
      readable: makeReadable([new TextEncoder().encode('{"t":"hello","codec":"avc1.640028"}\n')], { hangAfter: true }),
      writable: { getWriter: () => ({ async write(b) { serverWritten.push(new TextDecoder().decode(b)); } }) },
    };
    const incBidiReadable = {
      getReader() {
        let doneFirst = false;
        return {
          read() {
            if (!doneFirst) { doneFirst = true; return new Promise((res) => { pushServerBidi = (v) => res({ value: v, done: false }); }); }
            return new Promise(() => {});
          },
          releaseLock() {},
        };
      },
    };
    class LateServerBidiWT {
      constructor() {
        this.ready = Promise.resolve(); this.closed = new Promise(() => {});
        this.incomingBidirectionalStreams = incBidiReadable;
        this.incomingUnidirectionalStreams = makeReadable([], { hangAfter: true });
        this.datagrams = { readable: makeReadable([], { hangAfter: true }), writable: { getWriter: () => ({ async write() {} }) } };
      }
      createBidirectionalStream() { return Promise.resolve(clientBidi); }
      close() {}
    }
    const l = new PulseTransportLadder({
      wtUrl: "https://127.0.0.1:18774/wt", wtCertHash: new Uint8Array(32).fill(9), wtBidiFallbackMs: 20,
      WebTransportImpl: LateServerBidiWT, WebSocketImpl: undefined,
      onControl: (m) => receivedCtrl.push(m),
    });
    l.connect();
    await new Promise((r) => setTimeout(r, 45));
    assert.ok(clientWritten.length >= 1, "fallback client bidi attached first");
    pushServerBidi(serverBidi);
    await new Promise((r) => setTimeout(r, 20));
    l.sendControl({ t: "kf", force: true });
    await new Promise((r) => setTimeout(r, 15));
    assert.ok(receivedCtrl.some((m) => m.t === "hello"), "late server bidi reader attached");
    assert.ok(serverWritten.some((s) => s.includes('"t":"kf"')), "prefers late server bidi writable");
    l.destroy();
  }

  // P0 #2: Cross-origin token exfiltration protection
  const origLoc = globalThis.location;
  try {
    globalThis.location = { origin: "https://app.example.com" };
    assert.equal(appendToken("/ws", "sec"), "/ws?token=sec");
    assert.equal(appendToken("wss://app.example.com/ws", "sec"), "wss://app.example.com/ws?token=sec");
    assert.equal(appendToken("https://app.example.com/wt-cert-hash", "sec"), "https://app.example.com/wt-cert-hash?token=sec");
    assert.equal(appendToken("wss://evil.example/ws", "sec"), "wss://evil.example/ws", "blocks cross-origin wss token exfil");
    assert.equal(appendToken("https://evil.example/wt-cert-hash", "sec"), "https://evil.example/wt-cert-hash", "blocks cross-origin https token exfil");
    assert.equal(appendToken("//evil.example/ws", "sec"), "//evil.example/ws", "blocks protocol-relative cross-origin exfil");
    assert.equal(appendToken("ws://app.example.com/ws", "sec"), "ws://app.example.com/ws", "blocks insecure scheme downgrade");
    assert.equal(appendToken("wss://evil.example/ws", "sec", { allowCrossOrigin: true }), "wss://evil.example/ws?token=sec", "explicit opt-in works");

    globalThis.location = { origin: "http://127.0.0.1:8080" };
    assert.equal(appendToken("ws://localhost:18774/ws", "sec"), "ws://localhost:18774/ws?token=sec", "loopback-to-loopback allowed");
    assert.equal(appendToken("ws://[::1]:18774/ws", "sec"), "ws://[::1]:18774/ws?token=sec", "loopback IPv6 allowed");
    assert.equal(appendToken("wss://evil.example/ws", "sec"), "wss://evil.example/ws", "loopback-to-external blocked");
  } finally {
    if (origLoc === undefined) delete globalThis.location;
    else globalThis.location = origLoc;
  }

  // P1 #20: <pulse-viewer> dynamic attribute updates & reconnect
  {
    const attrs = new Map([["ws-url", "ws://127.0.0.1:18774/ws"], ["token", "tok1"], ["auto-connect", "false"]]);
    const el = new PulseViewerElement();
    el._canvas = makeFakeCanvas({ withOffscreen: false });
    el._banner = { classList: { add() {}, remove() {} } };
    el._bannerText = { textContent: "" };
    el.hasAttribute = (k) => attrs.has(k);
    el.getAttribute = (k) => attrs.get(k) ?? null;
    const urlsOpened = [];
    class ReconnWS {
      static OPEN = 1;
      constructor(url) { urlsOpened.push(url); this.url = url; this.readyState = 0; this.bufferedAmount = 0; queueMicrotask(() => { this.readyState = 1; this.onopen?.(); }); }
      send() {}
      close() { this.readyState = 3; }
    }
    el._createClient({ WebSocketImpl: ReconnWS, WebTransportImpl: undefined, VideoDecoderImpl: null, EncodedVideoChunkImpl: null, pauseWhenHidden: false });
    attrs.set("auto-resize", "true");
    el.attributeChangedCallback("auto-resize", null, "true");
    assert.equal(el._client.autoResize, true);
    attrs.set("auto-resize", "false");
    el.attributeChangedCallback("auto-resize", "true", "false");
    assert.equal(el._client.autoResize, false);
    attrs.set("auto-connect", "true");
    el.attributeChangedCallback("auto-connect", "false", "true");
    await new Promise((r) => setTimeout(r, 15));
    assert.equal(urlsOpened.at(-1), "ws://127.0.0.1:18774/ws?token=tok1");
    attrs.set("token", "tok2");
    el.attributeChangedCallback("token", "tok1", "tok2");
    await new Promise((r) => setTimeout(r, 15));
    assert.equal(urlsOpened.at(-1), "ws://127.0.0.1:18774/ws?token=tok2", "reconnected with updated token");
    attrs.set("ws-url", "ws://127.0.0.1:19999/ws");
    el.attributeChangedCallback("ws-url", "ws://127.0.0.1:18774/ws", "ws://127.0.0.1:19999/ws");
    await new Promise((r) => setTimeout(r, 15));
    assert.equal(urlsOpened.at(-1), "ws://127.0.0.1:19999/ws?token=tok2", "reconnected with updated ws-url");
    el.disconnectedCallback();
  }
});

console.log(`\nALL ${passed} PULSE CANONICAL SDK TESTS PASSED.`);
