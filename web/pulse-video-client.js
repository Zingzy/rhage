// Pulse Canonical Client SDK — Main-Thread Facade + Worker/Fallback Bridge, Bulletproof Input, Visibility Lifecycle & Synced Audio
import { PulseVideoPipeline, PulseTransportLadder, loadOptionalFecWasm, DEFAULT_CODEC, DEFAULT_WATCHDOG_MS } from "./pulse-video-worker.js";

const SPECIAL_KEYSYMS = {
  Backspace: 0xff08, Tab: 0xff09, Enter: 0xff0d, Pause: 0xff13, ScrollLock: 0xff14, Escape: 0xff1b, Delete: 0xffff,
  Home: 0xff50, ArrowLeft: 0xff51, ArrowUp: 0xff52, ArrowRight: 0xff53, ArrowDown: 0xff54,
  PageUp: 0xff55, PageDown: 0xff56, End: 0xff57, PrintScreen: 0xff61, Insert: 0xff63, NumLock: 0xff7f,
  F1: 0xffbe, F2: 0xffbf, F3: 0xffc0, F4: 0xffc1, F5: 0xffc2, F6: 0xffc3,
  F7: 0xffc4, F8: 0xffc5, F9: 0xffc6, F10: 0xffc7, F11: 0xffc8, F12: 0xffc9,
  Shift: 0xffe1, Control: 0xffe3, CapsLock: 0xffe5, Alt: 0xffe9, Meta: 0xffeb, AltGraph: 0xfe03,
};

const CURSOR_CACHE_MAX = 64, CURSOR_CSS_MAX_DIM = 128;
const BARCODE_MAGIC = 0xa5, BARCODE_X = 8, BARCODE_Y = 8, BARCODE_CELL_W = 8, BARCODE_CELL_H = 12, BARCODE_COLS = 40, BARCODE_ROWS = 2;
const BARCODE_W = BARCODE_COLS * BARCODE_CELL_W, BARCODE_H = BARCODE_ROWS * BARCODE_CELL_H;
const ECHO_CLEAR_KEYS = new Set([
  "Enter", "Escape", "Tab", "Backspace", "Delete",
  "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown",
  "Home", "End", "PageUp", "PageDown",
]);
const absNow = () => (typeof performance !== "undefined" ? (performance.timeOrigin || 0) + performance.now() : Date.now());
const perfNow = () => (typeof performance !== "undefined" ? performance.now() : Date.now());

const isLoopbackHost = (h) => /^(?:(?:.+\.)?localhost|127(?:\.\d{1,3}){3}|\[?::1\]?)$/i.test(h || "");
const normProto = (p) => (p === "ws:" ? "http:" : p === "wss:" ? "https:" : p);

export function appendToken(rawUrl, token, opts = {}) {
  if (!rawUrl || !token) return rawUrl || "";
  if (/[?&]token=/.test(rawUrl)) return rawUrl;
  const allowCrossOrigin = typeof opts === "boolean" ? opts : Boolean(opts?.allowCrossOrigin);
  if (!allowCrossOrigin && globalThis.location?.origin && globalThis.location.origin !== "null") {
    if (/^\s|[\\\x00-\x1f]/.test(rawUrl)) return rawUrl;
    try {
      const loc = new URL(globalThis.location.origin);
      const u = new URL(rawUrl, loc.href);
      if (u.protocol !== "http:" && u.protocol !== "https:" && u.protocol !== "ws:" && u.protocol !== "wss:") return rawUrl;
      const sameOrigin = normProto(u.protocol) === normProto(loc.protocol) && u.host === loc.host;
      const bothLoopback = isLoopbackHost(loc.hostname) && isLoopbackHost(u.hostname);
      if (!sameOrigin && !bothLoopback) return rawUrl;
    } catch {
      return rawUrl;
    }
  }
  const sep = rawUrl.includes("?") ? "&" : "?";
  return `${rawUrl}${sep}token=${encodeURIComponent(token)}`;
}

export function mapKeysym(key) {
  if (typeof key !== "string" || !key.length) return null;
  if (SPECIAL_KEYSYMS[key] !== undefined) return SPECIAL_KEYSYMS[key];
  if (key.length !== 1) return null;
  const cp = key.codePointAt(0);
  return cp <= 0x7e ? cp : 0x01000000 + cp;
}

export function normPt(el, cx, cy, fw, fh) {
  const r = el.getBoundingClientRect();
  if (!r.width || !r.height) return null;
  const va = (fw || el.width || 1280) / (fh || el.height || 720), ba = r.width / r.height;
  let dw = r.width, dh = r.height, ox = 0, oy = 0;
  if (ba > va) { dw = r.height * va; ox = (r.width - dw) / 2; }
  else { dh = r.width / va; oy = (r.height - dh) / 2; }
  return { x: Math.max(0, Math.min(1, (cx - r.left - ox) / dw)), y: Math.max(0, Math.min(1, (cy - r.top - oy) / dh)) };
}

export function decodeBarcodeRGBA(rgba) {
  if (!rgba || rgba.length < BARCODE_W * BARCODE_H * 4) return null;
  const bytes = new Uint8Array(10);
  for (let bit = 0; bit < 80; bit++) {
    const row = bit < 40 ? 0 : 1, col = bit < 40 ? bit : bit - 40;
    const cx0 = col * BARCODE_CELL_W + 2, cy0 = row * BARCODE_CELL_H + 4;
    let lumaSum = 0;
    for (let dy = 0; dy < 4; dy++) {
      const yOff = (cy0 + dy) * BARCODE_W;
      for (let dx = 0; dx < 4; dx++) {
        const idx = (yOff + cx0 + dx) * 4;
        lumaSum += 0.299 * rgba[idx] + 0.587 * rgba[idx + 1] + 0.114 * rgba[idx + 2];
      }
    }
    if (lumaSum >= 128 * 16) bytes[bit >> 3] |= 1 << (7 - (bit & 7));
  }
  if (bytes[0] !== BARCODE_MAGIC) return null;
  let cksum = 0x5a;
  for (let i = 0; i < 9; i++) {
    cksum = (cksum ^ bytes[i]) & 0xff;
    cksum = ((cksum << 1) | (cksum >>> 7)) & 0xff;
  }
  if (cksum !== bytes[9]) return null;
  const frameIdx = (bytes[1] << 16) | (bytes[2] << 8) | bytes[3];
  const wallMsU32 = ((bytes[4] << 24) | (bytes[5] << 16) | (bytes[6] << 8) | bytes[7]) >>> 0;
  return { frameIdx, wallMsU32, subMs: bytes[8] * 0.004 };
}

function summarize(arr) {
  if (!arr.length) return { latest: 0, avg: 0, p50: 0, p95: 0, p99: 0, min: 0, max: 0, count: 0 };
  const sorted = arr.slice().sort((a, b) => a - b);
  let sum = 0;
  for (let i = 0; i < sorted.length; i++) sum += sorted[i];
  const pick = (p) => sorted[Math.min(sorted.length - 1, Math.floor((sorted.length - 1) * p))];
  const r = (v) => Math.round(v * 1000) / 1000;
  return { latest: r(arr[arr.length - 1]), avg: r(sum / sorted.length), p50: r(pick(0.5)), p95: r(pick(0.95)), p99: r(pick(0.99)), min: r(sorted[0]), max: r(sorted[sorted.length - 1]), count: sorted.length };
}

export class LocalKeyEcho {
  constructor(opts = {}) {
    this.canvas = opts.canvas || null;
    this.enabled = Boolean(opts.enabled);
    this.timeoutMs = opts.timeoutMs ?? 500;
    this.onChange = opts.onChange || null;
    this._anchor = null;
    this._text = "";
    this._timer = 0;
    this._el = null;
    this._charAdvPx = 7.8;
    this.keyEchoOnsetMs = 0;
    this.keyEchoCount = 0;
    this.keyEchoReconciles = 0;
  }

  _ensureEl() {
    if (this._el || typeof document === "undefined" || !document.body) return this._el;
    const el = document.createElement("div");
    el.setAttribute("data-pulse-local-echo", "1");
    el.setAttribute("aria-hidden", "true");
    el.style.cssText = [
      "position:fixed", "z-index:25", "pointer-events:none", "display:none",
      "font-family:ui-monospace,SFMono-Regular,Menlo,Monaco,Consolas,monospace",
      "font-size:13px", "line-height:1.25", "letter-spacing:0.01em",
      "color:rgba(232,238,247,0.94)", "background:rgba(8,12,20,0.78)",
      "border-bottom:1.5px dotted rgba(34,211,238,0.85)",
      "border-right:1.5px solid rgba(34,211,238,0.92)",
      "padding:1px 4px", "border-radius:3px", "white-space:pre",
      "box-shadow:0 4px 14px rgba(0,0,0,0.45)", "transform:translate3d(0,0,0)",
    ].join(";");
    document.body.appendChild(el);
    this._el = el;
    return el;
  }

  setAnchor(clientX, clientY) {
    if (Number.isFinite(clientX) && Number.isFinite(clientY)) this._anchor = { x: clientX, y: clientY };
    this.clear(false);
  }

  _armTimer() {
    if (this._timer) clearTimeout(this._timer);
    this._timer = setTimeout(() => { this._timer = 0; this.clear(false); }, this.timeoutMs);
  }

  _resolvePos() {
    const r = this.canvas?.getBoundingClientRect?.();
    let x = this._anchor ? this._anchor.x : (r ? r.left + r.width * 0.5 : 120);
    let y = this._anchor ? this._anchor.y - 12 : (r ? r.top + r.height * 0.5 - 12 : 120);
    if (r && r.width > 0 && r.height > 0) {
      x = Math.max(r.left + 6, Math.min(r.right - 24, x));
      y = Math.max(r.top + 6, Math.min(r.bottom - 24, y));
    }
    return { x: Math.round(x), y: Math.round(y) };
  }

  onKeyDown(e) {
    if (!this.enabled || !e) return false;
    if (e.ctrlKey || e.metaKey || e.altKey || ECHO_CLEAR_KEYS.has(e.key)) { this.clear(false); return false; }
    if (typeof e.key !== "string" || e.key.length !== 1) return false;
    const t0 = perfNow();
    if (this._text.length >= 64) this._text = this._text.slice(-63);
    this._text += e.key;
    this.keyEchoCount++;
    const { x, y } = this._resolvePos();
    const el = this._ensureEl();
    if (el) {
      el.textContent = this._text;
      el.style.left = `${x}px`;
      el.style.top = `${y}px`;
      el.style.display = "inline-block";
      el.dataset.caretX = String(Math.round(x + this._text.length * this._charAdvPx));
      el.dataset.echoLen = String(this._text.length);
    }
    this.keyEchoOnsetMs = +Math.max(0.05, perfNow() - t0).toFixed(2);
    this._armTimer();
    this.onChange?.(this.getStats());
    return true;
  }

  onServerFrame() {
    if (!this._text.length) return;
    this.keyEchoReconciles++;
    this.clear(true);
  }

  onPointerMove() { if (this._text.length) this.clear(false); }

  clear(reconciled = false) {
    if (this._timer) { clearTimeout(this._timer); this._timer = 0; }
    const had = this._text.length > 0;
    this._text = "";
    if (this._el) {
      this._el.textContent = "";
      this._el.style.display = "none";
      this._el.dataset.echoLen = "0";
    }
    if (had || reconciled) this.onChange?.(this.getStats());
  }

  setEnabled(enabled) {
    this.enabled = Boolean(enabled);
    if (!this.enabled) this.clear(false);
    this.onChange?.(this.getStats());
  }

  isEnabled() { return this.enabled; }
  isActive() { return this._text.length > 0; }

  getStats() {
    return {
      localEcho: this.enabled,
      localEchoActive: this._text.length > 0,
      keyEchoOnsetMs: this.keyEchoOnsetMs,
      keyEchoCount: this.keyEchoCount,
      keyEchoReconciles: this.keyEchoReconciles,
    };
  }

  destroy() {
    this.clear(false);
    if (this._el) { try { this._el.remove(); } catch {} this._el = null; }
  }
}

export class AudioPlayer {
  constructor(opts = {}) {
    this.AudioContextImpl = opts.AudioContextImpl || globalThis.AudioContext || globalThis.webkitAudioContext || null;
    this.AudioDecoderImpl = opts.AudioDecoderImpl || globalThis.AudioDecoder || null;
    this.EncodedAudioChunkImpl = opts.EncodedAudioChunkImpl || globalThis.EncodedAudioChunk || null;
    this.AudioWorkletNodeImpl = opts.AudioWorkletNodeImpl || globalThis.AudioWorkletNode || null;
    this.workletUrl = opts.workletUrl || "/pulse-audio-worklet.js";
    this.useWorklet = opts.useWorklet !== false;
    this.onStats = opts.onStats || null;
    this.targetJitterSec = opts.targetJitterSec ?? 0.03;
    this.maxLatencySec = opts.maxLatencySec ?? 0.16;
    this.ringCap = opts.ringCap ?? 6;
    this.ctx = null; this.nextPlayTime = 0;
    this.muted = opts.muted !== false;
    this.ring = []; this.packetsPlayed = 0; this.packetsDropped = 0;
    this.audioBufferMs = 0; this.audioUnderruns = 0; this.audioFramesPlayed = 0;
    this.usingWorklet = false; this._workletNode = null; this._workletLoading = false; this._workletFailed = false;
    this._opus = null; this._opusKey = ""; this._destroyed = false; this._onStateChange = null;
  }

  getStats() {
    return {
      audioBufferMs: this.audioBufferMs,
      audioUnderruns: this.audioUnderruns,
      audioFramesPlayed: this.audioFramesPlayed,
      audioUsingWorklet: this.usingWorklet,
      audioMuted: this.muted,
      audioPlaying: !this.muted && Boolean(this.ctx && this.ctx.state === "running"),
    };
  }

  _isPausedState() {
    return !this.ctx || this.ctx.state === "suspended" || this.ctx.state === "interrupted";
  }

  _flushRing() {
    if (this._destroyed || this.muted || this._isPausedState() || this._workletLoading || !this.ring.length) return;
    const queued = this.ring.splice(0, this.ring.length);
    for (const pkt of queued) this.enqueue(pkt);
  }

  _initWorklet() {
    if (this._destroyed || !this.useWorklet || this._workletNode || this._workletLoading || this._workletFailed) return false;
    if (!this.ctx?.audioWorklet || typeof this.ctx.audioWorklet.addModule !== "function" || typeof this.AudioWorkletNodeImpl !== "function") return false;
    this._workletLoading = true;
    const ctxRef = this.ctx;
    Promise.resolve(ctxRef.audioWorklet.addModule(this.workletUrl)).then(() => {
      this._workletLoading = false;
      if (this._destroyed || this.ctx !== ctxRef) return;
      try {
        const node = new this.AudioWorkletNodeImpl(ctxRef, "pulse-audio-processor", {
          numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2],
        });
        node.connect(ctxRef.destination);
        node.port.onmessage = (ev) => {
          const d = ev.data;
          if (!d || d.type !== "stats" || this._destroyed) return;
          this.audioBufferMs = d.audioBufferMs || 0;
          this.audioUnderruns = d.audioUnderruns || 0;
          this.audioFramesPlayed = d.audioFramesPlayed || 0;
          this.onStats?.(this.getStats());
        };
        this._workletNode = node;
        this.usingWorklet = true;
      } catch {
        this._workletFailed = true;
      }
      this._flushRing();
      this.onStats?.(this.getStats());
    }, () => {
      this._workletLoading = false;
      this._workletFailed = true;
      this._flushRing();
    });
    return true;
  }

  unlock() {
    if (this._destroyed || !this.AudioContextImpl) return false;
    if (!this.ctx) {
      try { this.ctx = new this.AudioContextImpl({ sampleRate: 48000, latencyHint: "interactive" }); }
      catch {
        try { this.ctx = new this.AudioContextImpl({ latencyHint: "interactive" }); }
        catch { return false; }
      }
      this._onStateChange = () => {
        if (this._destroyed || !this.ctx) return;
        if (this.ctx.state === "interrupted") {
          this.ring.length = 0;
          this.nextPlayTime = 0;
          try { this._workletNode?.port?.postMessage({ type: "reset" }); } catch {}
          if (!this.muted) Promise.resolve(this.ctx.resume?.()).catch(() => {});
        } else if (this.ctx.state === "running" && !this.muted) {
          this._flushRing();
        }
        this.onStats?.(this.getStats());
      };
      if (typeof this.ctx.addEventListener === "function") this.ctx.addEventListener("statechange", this._onStateChange);
      else this.ctx.onstatechange = this._onStateChange;
    }
    this._initWorklet();
    if (this.ctx.state === "suspended" || this.ctx.state === "interrupted") {
      Promise.resolve(this.ctx.resume?.()).then(() => { this._flushRing(); this.onStats?.(this.getStats()); }, () => {});
    } else if (!this._workletLoading) {
      this._flushRing();
    }
    return true;
  }

  reset() {
    this.ring.length = 0;
    this.nextPlayTime = 0;
    this.audioBufferMs = 0;
    this._resetOpus();
    try { this._workletNode?.port?.postMessage({ type: "reset" }); } catch {}
    this.onStats?.(this.getStats());
  }

  setMuted(muted) {
    this.muted = Boolean(muted);
    if (this.muted) {
      this.reset();
    } else {
      this.ring.length = 0;
      this.nextPlayTime = 0;
      try { this._workletNode?.port?.postMessage({ type: "reset" }); } catch {}
      this.unlock();
      this.onStats?.(this.getStats());
    }
  }

  isMuted() { return this.muted; }

  _scheduleBuffer(ab) {
    const now = this.ctx.currentTime;
    if (this.nextPlayTime < now + 0.004 || this.nextPlayTime > now + this.maxLatencySec) {
      if (this.packetsPlayed > 0 && this.nextPlayTime < now) this.audioUnderruns++;
      this.nextPlayTime = now + this.targetJitterSec;
    }
    const node = this.ctx.createBufferSource();
    node.buffer = ab;
    node.connect(this.ctx.destination);
    node.start(this.nextPlayTime);
    this.nextPlayTime += ab.duration;
    this.packetsPlayed++;
    this.audioFramesPlayed = this.packetsPlayed;
    this.audioBufferMs = +Math.max(0, (this.nextPlayTime - now) * 1000).toFixed(1);
    this.onStats?.(this.getStats());
  }

  _playAudioData(ad) {
    try {
      if (this._destroyed || this.muted || this._isPausedState()) return;
      const ch = Math.max(1, Math.min(8, ad.numberOfChannels || 2));
      const frames = ad.numberOfFrames || 0;
      const sr = ad.sampleRate || 48000;
      if (!frames) return;
      if (this.usingWorklet && this._workletNode) {
        const planes = [], transfer = [];
        for (let c = 0; c < ch; c++) {
          const dst = new Float32Array(frames);
          ad.copyTo(dst, { planeIndex: c, format: "f32-planar" });
          planes.push(dst);
          transfer.push(dst.buffer);
        }
        this._workletNode.port.postMessage({ type: "f32", channels: planes, sampleRate: sr }, transfer);
        this.packetsPlayed++;
        return;
      }
      const ab = this.ctx.createBuffer(ch, frames, sr);
      for (let c = 0; c < ch; c++) ad.copyTo(ab.getChannelData(c), { planeIndex: c, format: "f32-planar" });
      this._scheduleBuffer(ab);
    } finally { ad.close?.(); }
  }

  _resetOpus() {
    const d = this._opus; this._opus = null; this._opusKey = "";
    if (d) try { if (d.state !== "closed") d.close(); } catch {}
  }

  enqueue(pkt) {
    if (this._destroyed || this.muted || !pkt?.buffer || !pkt.byteLength) return false;
    if (this._isPausedState() || this._workletLoading) {
      if (this.ring.length >= this.ringCap) { this.ring.shift(); this.packetsDropped++; }
      this.ring.push(pkt);
      return false;
    }
    const ch = Math.max(1, Math.min(8, pkt.channels || 2)), sr = pkt.sampleRate || 48000;
    if (pkt.codec === 1) {
      const frames = Math.floor(pkt.byteLength / (2 * ch));
      if (frames <= 0) return false;
      if (this.usingWorklet && this._workletNode) {
        const transfer = pkt.buffer instanceof ArrayBuffer ? [pkt.buffer] : [];
        this._workletNode.port.postMessage({
          type: "pcm16", buffer: pkt.buffer, byteOffset: pkt.byteOffset || 0,
          byteLength: pkt.byteLength, channels: ch, sampleRate: sr, seq: pkt.seq || 0,
        }, transfer);
        this.packetsPlayed++;
        return true;
      }
      const ab = this.ctx.createBuffer(ch, frames, sr), len = frames * ch, off = pkt.byteOffset || 0;
      const src = (off & 1) === 0 ? new Int16Array(pkt.buffer, off, len) : new Int16Array(pkt.buffer.slice(off, off + len * 2));
      for (let c = 0; c < ch; c++) {
        const dst = ab.getChannelData(c);
        for (let i = 0; i < frames; i++) dst[i] = src[i * ch + c] / 32768;
      }
      this._scheduleBuffer(ab);
      return true;
    }
    if (pkt.codec === 2 && this.AudioDecoderImpl && this.EncodedAudioChunkImpl) {
      const key = `${sr}:${ch}`;
      if (!this._opus || this._opus.state === "closed" || this._opusKey !== key) {
        this._resetOpus();
        this._opus = new this.AudioDecoderImpl({ output: (ad) => this._playAudioData(ad), error: () => this._resetOpus() });
        this._opus.configure({ codec: "opus", sampleRate: sr, numberOfChannels: ch });
        this._opusKey = key;
      }
      try {
        const data = new Uint8Array(pkt.buffer, pkt.byteOffset || 0, pkt.byteLength);
        this._opus.decode(new this.EncodedAudioChunkImpl({ type: "key", timestamp: Number(pkt.serverPtsUs || 0n), data }));
        return true;
      } catch { this._resetOpus(); }
    }
    this.packetsDropped++;
    return false;
  }

  destroy() {
    this._destroyed = true; this.ring.length = 0; this.nextPlayTime = 0;
    this.usingWorklet = false; this._workletLoading = false;
    if (this._workletNode) {
      try { this._workletNode.port.onmessage = null; this._workletNode.disconnect(); } catch {}
      this._workletNode = null;
    }
    this._resetOpus();
    if (this.ctx) {
      const c = this.ctx; this.ctx = null;
      if (this._onStateChange && typeof c.removeEventListener === "function") {
        try { c.removeEventListener("statechange", this._onStateChange); } catch {}
      } else {
        try { c.onstatechange = null; } catch {}
      }
      try { c.close?.()?.catch?.(() => {}); } catch {}
    }
  }
}

function createDirectWorkerAdapter(canvas, opts, emit) {
  let pipeline = null, ladder = null, destroyed = false, statsTimer = 0;
  const now = opts.now || perfNow;
  const postState = (extra = {}) => emit({
    type: "state", state: pipeline?.state || "idle", transport: pipeline?.transport || "ws",
    codec: pipeline?.codec || DEFAULT_CODEC, detail: pipeline?.lastError || "",
    natType: ladder?.natType || "", publicAddr: ladder?.publicAddr || "", ...extra,
  });
  return {
    postMessage(msg) {
      if (!msg || destroyed) return;
      if (msg.type === "init") {
        ladder = new PulseTransportLadder({
          wsUrl: msg.wsUrl || "", wtCertHashUrl: msg.wtCertHashUrl || "", wtUrl: msg.wtUrl || "",
          wtCertHash: msg.wtCertHash || null, watchdogMs: msg.watchdogMs ?? DEFAULT_WATCHDOG_MS,
          now, fetchImpl: opts.fetchImpl, WebTransportImpl: opts.WebTransportImpl, WebSocketImpl: opts.WebSocketImpl,
          onBinary: (b) => pipeline?.ingestBinary(b),
          onControl: (m) => {
            if (!m || typeof m !== "object") return;
            if (m.t === "hello") { pipeline?.handleHello(m); postState(); }
            else if (m.t === "scrollAck" || m.t === "scroll_ack") pipeline?.onScrollAck(m.scrollSeq ?? m.scroll_seq ?? m.seq, m.actualDx ?? m.dx, m.actualDy ?? m.dy, now(), m.rect, m.moved);
            else if (m.t === "pong") pipeline?.onPong(m.ts, Boolean(m.scrollAck));
            else if (m.t === "cur" || m.t === "cursor") emit({ type: "cursor", msg: m });
            else if (m.t === "clip" || m.t === "clipboard") emit({ type: "clip", text: typeof m.text === "string" ? m.text : "", msg: m });
            else emit({ type: "message", msg: m });
          },
          onState: ({ state, transport, reason }) => {
            if (!pipeline) return;
            if (state === "reconnecting" || state === "disconnected" || (state === "connecting" && pipeline.state === "connected")) pipeline.resetSession();
            pipeline.setTransport(transport);
            pipeline.setState(state);
            postState(reason ? { reason } : {});
            if (state === "connected") pipeline.probeAndSendCaps();
          },
        });
        pipeline = new PulseVideoPipeline({
          canvas, scrollTimewarp: Boolean(msg.scrollTimewarp), requireVerifiedRect: msg.requireVerifiedRect !== false,
          rttEstimateMs: msg.rttEstimateMs || 0, now, sendControl: (o) => ladder?.sendControl(o),
          VideoDecoderImpl: opts.VideoDecoderImpl, EncodedVideoChunkImpl: opts.EncodedVideoChunkImpl,
          requestAnimationFrameImpl: opts.requestAnimationFrameImpl, cancelAnimationFrameImpl: opts.cancelAnimationFrameImpl,
          onState: (st) => postState(st),
          onFramePainted: (info) => emit({ type: "framePainted", info }),
          onTimewarp: (tw) => emit({ type: "timewarp", tw }),
          onCursor: (c) => emit({ type: "cursor09", hotX: c.hotX, hotY: c.hotY, w: c.w, h: c.h, hash: c.hash, byteOffset: c.byteOffset, byteLength: c.byteLength, buffer: c.buffer }),
          onAudio: (a) => emit({ type: "audio", codec: a.codec, channels: a.channels, frameMs: a.frameMs, sampleRate: a.sampleRate, seq: a.seq, serverPtsUs: a.serverPtsUs, byteOffset: a.byteOffset, byteLength: a.byteLength, buffer: a.buffer }),
        });
        if (msg.fecWasmUrl) loadOptionalFecWasm(msg.fecWasmUrl, opts.fetchImpl).then((w) => { if (w && !destroyed) pipeline?.setFecWasm(w); });
        statsTimer = setInterval(() => { if (pipeline && !destroyed) emit({ type: "stats", stats: { ...pipeline.getStats(), natType: ladder?.natType || "", publicAddr: ladder?.publicAddr || "" } }); }, 250);
      } else if (msg.type === "connect") ladder?.connect({ wsUrl: msg.wsUrl, wtCertHashUrl: msg.wtCertHashUrl });
      else if (msg.type === "disconnect") { ladder?.disconnect(); pipeline?.resetSession(); pipeline?.setState("disconnected"); postState(); }
      else if (msg.type === "pause") { pipeline?.cancelTimewarp(true, true); pipeline?.flushQueue(); ladder?.sendControl({ t: "pause" }); }
      else if (msg.type === "resume") { pipeline?.flushQueue(); ladder?.sendControl({ t: "resume" }); pipeline?.requestKeyframe(now(), true); }
      else if (msg.type === "kf") pipeline?.requestKeyframe(now(), true);
      else if (msg.type === "setTimewarp") pipeline?.setScrollTimewarp(msg.enabled);
      else if (msg.type === "cancelTimewarp") pipeline?.cancelTimewarp(true, true);
      else if (msg.type === "input" && msg.event) {
        if (msg.event.t === "wp" && msg.scrollSeq > 0) pipeline?.recordScroll(msg.scrollSeq, msg.event.dx, msg.event.dy, msg.tsAbs || 0, now(), msg.event.x ?? -1, msg.event.y ?? -1);
        else if ((msg.event.t === "b" && msg.event.d) || (msg.event.t === "k" && msg.event.d) || msg.event.t === "release") pipeline?.cancelTimewarp(true, true);
        if (msg.event.t === "m" || msg.event.t === "b") pipeline?.notifyPointer();
        ladder?.sendControl(msg.scrollSeq > 0 ? { ...msg.event, scrollSeq: msg.scrollSeq } : msg.event);
      } else if (msg.type === "resize" && msg.w > 0 && msg.h > 0) {
        pipeline?.cancelTimewarp(true, true);
        ladder?.sendControl({ t: "resize", w: Math.round(msg.w), h: Math.round(msg.h) });
      } else if (msg.type === "clip") ladder?.sendControl({ t: "clip", text: typeof msg.text === "string" ? msg.text : "" });
      else if (msg.type === "snapshotRegion") {
        const reg = pipeline?.snapshotRegion(msg.x, msg.y, msg.w, msg.h);
        if (!reg) emit({ type: "snapshotRegionResult", id: msg.id, error: "not_ready" });
        else emit({ type: "snapshotRegionResult", id: msg.id, ...reg });
      } else if (msg.type === "destroy") {
        destroyed = true;
        if (statsTimer) { clearInterval(statsTimer); statsTimer = 0; }
        ladder?.destroy(); ladder = null;
        pipeline?.destroy(); pipeline = null;
      }
    },
    terminate() { this.postMessage({ type: "destroy" }); },
    getPipeline() { return pipeline; },
    getLadder() { return ladder; },
  };
}

export class PulseVideoClient {
  constructor(opts = {}) {
    if (!opts.canvas) throw new Error("PulseVideoClient requires opts.canvas");
    const fw = opts.canvas.width || 1280, fh = opts.canvas.height || 720;
    const token = opts.token !== undefined
      ? String(opts.token || "")
      : (typeof location !== "undefined" && typeof location.search === "string" ? (new URLSearchParams(location.search).get("token") || "") : "");
    const scrollTimewarp = Boolean(opts.scrollTimewarp);
    const requireVerifiedRect = opts.requireVerifiedRect !== false;
    const localEcho = Boolean(opts.localEcho);
    const isMac = opts.isMac !== undefined
      ? Boolean(opts.isMac)
      : (typeof navigator !== "undefined" && /mac|iphone|ipad/i.test(navigator.userAgentData?.platform || navigator.platform || navigator.userAgent || ""));

    const allowCrossOriginToken = Boolean(opts.allowCrossOriginToken);
    const tokenOpts = { allowCrossOrigin: allowCrossOriginToken };
    const rawWsUrl = opts.wsUrl || "";
    const rawWtCertHashUrl = opts.wtCertHashUrl || "";
    const rawFecWasmUrl = opts.fecWasmUrl || "";
    const rawClipboardUrl = opts.clipboardUrl || "";
    const wsUrl = appendToken(rawWsUrl, token, tokenOpts);
    const wtCertHashUrl = appendToken(rawWtCertHashUrl, token, tokenOpts);
    const fecWasmUrl = appendToken(rawFecWasmUrl, token, tokenOpts);
    const clipboardUrl = appendToken(rawClipboardUrl, token, tokenOpts);
    const workerUrl = appendToken(opts.workerUrl || "/pulse-video-worker.js", token, tokenOpts);
    const workletUrl = appendToken(opts.audioOptions?.workletUrl || "/pulse-audio-worklet.js", token, tokenOpts);

    Object.assign(this, {
      canvas: opts.canvas, token, wsUrl, wtCertHashUrl, fecWasmUrl, clipboardUrl, workerUrl,
      _allowCrossOriginToken: allowCrossOriginToken, _rawWsUrl: rawWsUrl, _rawWtCertHashUrl: rawWtCertHashUrl,
      _rawFecWasmUrl: rawFecWasmUrl, _rawClipboardUrl: rawClipboardUrl,
      _ResizeObserverImpl: opts.ResizeObserverImpl || globalThis.ResizeObserver,
      watchdogMs: opts.watchdogMs ?? DEFAULT_WATCHDOG_MS,
      autoResize: Boolean(opts.autoResize), resizeDebounceMs: opts.resizeDebounceMs ?? 250,
      scrollTimewarp, requireVerifiedRect, localEcho, rttEstimateMs: opts.rttEstimateMs || 0,
      pauseWhenHidden: opts.pauseWhenHidden !== false,
      disconnectWhenHidden: Boolean(opts.disconnectWhenHidden),
      clipboardPasteShortcut: opts.clipboardPasteShortcut !== false,
      exposeGlobalStats: opts.exposeGlobalStats !== false,
      barcodeDetect: opts.barcodeDetect !== false,
      isMac,
      onStats: opts.onStats || null, onState: opts.onState || null, onCursor: opts.onCursor || null,
      onFramePainted: opts.onFramePainted || null, onInput: opts.onInput || null,
      onClipboard: opts.onClipboard || null, onAudio: opts.onAudio || null,
      audio: null, _echo: null, usingWorker: false,
      frameWidth: fw, frameHeight: fh, _listeners: [], _winListeners: [], _docListeners: [],
      _regions: new Map(), _nextId: 1, _destroyed: false, _ro: null, _winResize: null, _resizeTimer: 0, _lastResizeKey: "",
      _scrollSeq: 0, _cursorCache: new Map(), _curCanvas: null, _curSrcCanvas: null, _cursorUpdates: 0, _cursorCacheHits: 0,
      _heldKeys: new Map(), _deferredMeta: null, _suppressedUpCodes: new Set(), _capturedPointers: new Set(),
      _wheelRafId: 0, _wheelAccX: 0, _wheelAccY: 0, _wheelRemX: 0, _wheelRemY: 0, _wheelLastAt: 0, _wheelPt: null, _wheelTsAbs: 0,
      _pausedHidden: false, _hiddenDisconnected: false, _wasConnected: false,
      _clipboardUpdates: 0, _lastClipboardText: "",
      _barcodeState: "probe", _barcodeAttempts: 0, _barcodeInflight: false, _barcodeValid: 0, _barcodeInvalid: 0, _barcodeLastIdx: -1, _e2eSamples: [],
      _raf: opts.requestAnimationFrameImpl || (typeof globalThis.requestAnimationFrame === "function" ? globalThis.requestAnimationFrame.bind(globalThis) : null),
      _caf: opts.cancelAnimationFrameImpl || (typeof globalThis.cancelAnimationFrame === "function" ? globalThis.cancelAnimationFrame.bind(globalThis) : null),
      _win: opts.windowImpl !== undefined ? opts.windowImpl : (typeof globalThis.window !== "undefined" ? globalThis.window : null),
      _doc: opts.documentImpl !== undefined ? opts.documentImpl : (typeof globalThis.document !== "undefined" ? globalThis.document : null),
      _stats: {
        visFps: 0, p95GapMs: 0, freezesGt100: 0, decodeMs: 0, skips: 0, qDepth: 0, wireMbps: 0, crf: 0,
        srvGrabMs: 0, srvEncMs: 0, framesPainted: 0, keyframes: 0, paintovers: 0, fecRecovered: 0, fecWasmLoaded: false, audioFrames: 0,
        audioBufferMs: 0, audioUnderruns: 0, audioFramesPlayed: 0, audioUsingWorklet: false, audioMuted: true, audioPlaying: false,
        transport: "ws", natType: "", publicAddr: "", wtNatType: "", wtPublicAddr: "",
        width: fw, height: fh, codec: DEFAULT_CODEC, decoderAccel: "", is444: true, chroma: "444", state: "idle", lastError: "",
        scrollOnsetMs: 0, reconcileErrorPx: 0, cursorUpdates: 0, cursorCacheHits: 0, clipboardUpdates: 0, lastClipboardText: "",
        timewarpActive: false, timewarpDx: 0, timewarpDy: 0, scrollSeq: 0, scrollReconciles: 0, scrollTimewarp, rttEstimateMs: 0,
        localEcho, localEchoActive: false, keyEchoOnsetMs: 0, keyEchoCount: 0, keyEchoReconciles: 0,
        e2eMs: { latest: 0, avg: 0, p50: 0, p95: 0, p99: 0, min: 0, max: 0, count: 0, barcodeValid: 0, barcodeInvalid: 0, lastFrameIdx: -1 },
      },
    });

    if (opts.audio !== false) {
      this.audio = new AudioPlayer({
        muted: opts.muted !== undefined ? opts.muted : (opts.audioOptions?.muted !== undefined ? opts.audioOptions.muted : true),
        ...(opts.audioOptions || {}),
        workletUrl,
        onStats: (as) => { this._mergeStats(as); this.onStats?.(this._stats); },
      });
    }
    this._echo = new LocalKeyEcho({
      canvas: opts.canvas,
      enabled: localEcho,
      timeoutMs: opts.localEchoTimeoutMs ?? 500,
      onChange: (es) => { this._mergeStats(es); this.onStats?.(this._stats); },
    });
    this._publishGlobalStats();

    const WorkerImpl = opts.WorkerImpl !== undefined ? opts.WorkerImpl : globalThis.Worker;
    let offscreen = null;
    if (opts.useWorker !== false && typeof WorkerImpl === "function" && typeof this.canvas.transferControlToOffscreen === "function") {
      try { offscreen = this.canvas.transferControlToOffscreen(); } catch { offscreen = null; }
    }

    if (offscreen) {
      this.usingWorker = true;
      this.worker = new WorkerImpl(this.workerUrl, { type: "module" });
      this.worker.onmessage = (ev) => this._onWorkerMsg(ev.data);
      this.worker.onerror = (err) => this.onState?.({ state: "error", detail: String(err?.message || err) });
      this.worker.postMessage({
        type: "init", canvas: offscreen, wsUrl: this.wsUrl, wtCertHashUrl: this.wtCertHashUrl,
        fecWasmUrl: this.fecWasmUrl, watchdogMs: this.watchdogMs,
        scrollTimewarp: this.scrollTimewarp, requireVerifiedRect: this.requireVerifiedRect, rttEstimateMs: this.rttEstimateMs,
      }, [offscreen]);
    } else {
      this.usingWorker = false;
      this.worker = createDirectWorkerAdapter(this.canvas, opts, (data) => this._onWorkerMsg(data));
      this.worker.postMessage({
        type: "init", canvas: this.canvas, wsUrl: this.wsUrl, wtCertHashUrl: this.wtCertHashUrl,
        fecWasmUrl: this.fecWasmUrl, watchdogMs: this.watchdogMs,
        scrollTimewarp: this.scrollTimewarp, requireVerifiedRect: this.requireVerifiedRect, rttEstimateMs: this.rttEstimateMs,
      });
    }

    this._bindInput();
    if (this.pauseWhenHidden) this._bindVisibility();
    if (this.autoResize) this._bindResize(opts.ResizeObserverImpl || globalThis.ResizeObserver);
  }

  _publishGlobalStats() {
    if (this.exposeGlobalStats && typeof globalThis !== "undefined") {
      globalThis.__pulseStats = { ...this._stats };
    }
  }

  _mergeStats(partial) {
    const natType = partial.natType !== undefined ? partial.natType : this._stats.natType;
    const publicAddr = partial.publicAddr !== undefined ? partial.publicAddr : this._stats.publicAddr;
    const is444 = partial.is444 !== undefined ? partial.is444 : this._stats.is444;
    this._stats = {
      ...this._stats,
      ...partial,
      natType,
      publicAddr,
      wtNatType: natType,
      wtPublicAddr: publicAddr,
      chroma: is444 ? "444" : "420",
      cursorUpdates: this._cursorUpdates,
      cursorCacheHits: this._cursorCacheHits,
      clipboardUpdates: this._clipboardUpdates,
      lastClipboardText: this._lastClipboardText,
      scrollTimewarp: this.scrollTimewarp,
      e2eMs: { ...summarize(this._e2eSamples), barcodeValid: this._barcodeValid, barcodeInvalid: this._barcodeInvalid, lastFrameIdx: this._barcodeLastIdx },
      ...(this._echo ? this._echo.getStats() : { localEcho: this.localEcho }),
      ...(this.audio ? this.audio.getStats() : { audioMuted: true }),
    };
    this._publishGlobalStats();
  }

  _cursorViewportScale() {
    const r = this.canvas.getBoundingClientRect?.();
    const fw = this.frameWidth || this.canvas.width || 1280;
    const fh = this.frameHeight || this.canvas.height || 720;
    if (!r || !(r.width > 0) || !(r.height > 0) || !(fw > 0) || !(fh > 0)) return 1;
    const va = fw / fh, ba = r.width / r.height;
    return (ba > va ? r.height * va : r.width) / fw;
  }

  _rgbaToPngDataUrl(rgba, srcW, srcH, dstW = srcW, dstH = srcH) {
    if (typeof document === "undefined") return null;
    if (!this._curCanvas) this._curCanvas = document.createElement("canvas");
    const cv = this._curCanvas;
    if (cv.width !== dstW || cv.height !== dstH) { cv.width = dstW; cv.height = dstH; }
    const ctx = cv.getContext("2d");
    if (!ctx) return null;
    const pixels = (rgba.byteOffset === 0 && rgba.byteLength === rgba.buffer.byteLength) ? rgba : new Uint8ClampedArray(rgba);
    const img = new ImageData(pixels, srcW, srcH);
    ctx.clearRect(0, 0, dstW, dstH);
    if (dstW === srcW && dstH === srcH) {
      ctx.putImageData(img, 0, 0);
    } else {
      if (!this._curSrcCanvas) this._curSrcCanvas = document.createElement("canvas");
      const scv = this._curSrcCanvas;
      if (scv.width !== srcW || scv.height !== srcH) { scv.width = srcW; scv.height = srcH; }
      const sctx = scv.getContext("2d");
      if (!sctx) return null;
      sctx.clearRect(0, 0, srcW, srcH);
      sctx.putImageData(img, 0, 0);
      ctx.imageSmoothingEnabled = true;
      ctx.imageSmoothingQuality = "high";
      ctx.drawImage(scv, 0, 0, srcW, srcH, 0, 0, dstW, dstH);
    }
    return cv.toDataURL("image/png");
  }

  _applyCursor09(m) {
    if (!m || !(m.w > 0) || !(m.h > 0)) return;
    const rawScale = this._cursorViewportScale();
    let cssW = Math.max(1, Math.round(m.w * rawScale));
    let cssH = Math.max(1, Math.round(m.h * rawScale));
    if (cssW > CURSOR_CSS_MAX_DIM || cssH > CURSOR_CSS_MAX_DIM) {
      const fit = Math.min(CURSOR_CSS_MAX_DIM / cssW, CURSOR_CSS_MAX_DIM / cssH);
      cssW = Math.max(1, Math.min(CURSOR_CSS_MAX_DIM, Math.round(cssW * fit)));
      cssH = Math.max(1, Math.min(CURSOR_CSS_MAX_DIM, Math.round(cssH * fit)));
    }
    const hashKey = m.hash >>> 0, cacheKey = `${hashKey}:${cssW}x${cssH}`;
    const cached = this._cursorCache.get(cacheKey);
    let dataUrl = cached ? cached.dataUrl : null, cacheHit = false;
    if (dataUrl) {
      cacheHit = true; this._cursorCacheHits++;
      this._cursorCache.delete(cacheKey); this._cursorCache.set(cacheKey, cached);
    } else if (m.buffer && m.byteLength === m.w * m.h * 4) {
      const rgba = new Uint8ClampedArray(m.buffer, m.byteOffset || 0, m.byteLength);
      dataUrl = this._rgbaToPngDataUrl(rgba, m.w, m.h, cssW, cssH);
      if (dataUrl) {
        if (this._cursorCache.size >= CURSOR_CACHE_MAX) this._cursorCache.delete(this._cursorCache.keys().next().value);
        this._cursorCache.set(cacheKey, { w: cssW, h: cssH, dataUrl });
      }
    }
    if (!dataUrl) return;
    this._cursorUpdates++;
    const hx = Math.max(0, Math.min(cssW - 1, Math.round((m.hotX | 0) * (cssW / m.w))));
    const hy = Math.max(0, Math.min(cssH - 1, Math.round((m.hotY | 0) * (cssH / m.h))));
    if (this.canvas.style) this.canvas.style.cursor = `url(${dataUrl}) ${hx} ${hy}, auto`;
    this._mergeStats({});
    this.onStats?.(this._stats);
    this.onCursor?.({ t: "cursor09", w: m.w, h: m.h, cssW, cssH, hx, hy, scale: +(cssW / m.w).toFixed(4), hash: hashKey, dataUrl, cached: cacheHit });
  }

  _releaseAllInput() {
    this._echo?.clear(false);
    this._deferredMeta = null;
    this._suppressedUpCodes.clear();
    if (this._heldKeys.size) {
      for (const ks of this._heldKeys.values()) this.sendInput({ t: "k", ks, d: false });
      this._heldKeys.clear();
    }
    this.sendInput({ t: "release" });
  }

  _flushWheel() {
    this._wheelRafId = 0;
    const rx = this._wheelAccX, ry = this._wheelAccY;
    this._wheelAccX = 0; this._wheelAccY = 0;
    if (!rx && !ry) return;
    if (rx && Math.sign(rx) !== Math.sign(this._wheelRemX)) this._wheelRemX = 0;
    if (ry && Math.sign(ry) !== Math.sign(this._wheelRemY)) this._wheelRemY = 0;
    this._wheelRemX += rx; this._wheelRemY += ry;
    const dx = Math.trunc(this._wheelRemX), dy = Math.trunc(this._wheelRemY);
    this._wheelRemX -= dx; this._wheelRemY -= dy;
    if (!dx && !dy) return;
    const pt = this._wheelPt;
    const scrollSeq = this.scrollTimewarp ? ++this._scrollSeq : 0;
    this.sendInput({ t: "wp", x: pt ? pt.x : 0, y: pt ? pt.y : 0, dx, dy }, scrollSeq ? { scrollSeq, tsAbs: this._wheelTsAbs } : null);
  }

  _bindInput() {
    const el = this.canvas;
    if (typeof el.addEventListener !== "function") return;
    const on = (t, fn, o) => { el.addEventListener(t, fn, o); this._listeners.push([t, fn, o]); };
    let lastMove = -1e9;

    on("pointermove", (e) => {
      this._echo?.onPointerMove();
      const list = typeof e.getCoalescedEvents === "function" ? e.getCoalescedEvents() : [e];
      for (const ev of (list.length ? list : [e])) {
        const pt = normPt(el, ev.clientX, ev.clientY, this.frameWidth, this.frameHeight);
        if (!pt) continue;
        const ts = ev.timeStamp || perfNow();
        if (ts - lastMove < 4 && ts >= lastMove) continue;
        lastMove = ts;
        this.sendInput({ t: "m", x: pt.x, y: pt.y });
      }
    }, { passive: true });

    const onBtn = (down) => (e) => {
      if (down) {
        if (this.audio && !this.audio.isMuted()) this.audio.unlock();
        if (e.button === 0) this._echo?.setAnchor(e.clientX, e.clientY);
        else this._echo?.clear(false);
        if (e.pointerId !== undefined) {
          try { el.setPointerCapture?.(e.pointerId); this._capturedPointers.add(e.pointerId); } catch {}
        }
      } else if (e.pointerId !== undefined) {
        try {
          if (this._capturedPointers.has(e.pointerId) || el.hasPointerCapture?.(e.pointerId)) {
            el.releasePointerCapture?.(e.pointerId);
          }
        } catch {}
        this._capturedPointers.delete(e.pointerId);
      }
      const b = e.button === 0 ? 1 : e.button === 1 ? 2 : e.button === 2 ? 3 : null;
      const pt = normPt(el, e.clientX, e.clientY, this.frameWidth, this.frameHeight);
      if (b && pt) { if (down) el.focus?.(); this.sendInput({ t: "b", b, d: down, x: pt.x, y: pt.y }); }
    };
    on("pointerdown", onBtn(true));
    on("pointerup", onBtn(false));
    on("pointercancel", (e) => {
      if (e?.pointerId !== undefined) {
        try { el.releasePointerCapture?.(e.pointerId); } catch {}
        this._capturedPointers.delete(e.pointerId);
      }
      this._releaseAllInput();
    });

    on("wheel", (e) => {
      e.preventDefault();
      this._echo?.clear(false);
      const now = perfNow();
      if (now - this._wheelLastAt > 250) { this._wheelRemX = 0; this._wheelRemY = 0; }
      this._wheelLastAt = now;
      const scale = e.deltaMode === 2 ? 400 : e.deltaMode === 1 ? 24 : 1;
      this._wheelAccX += (e.deltaX || 0) * scale;
      this._wheelAccY += (e.deltaY || 0) * scale;
      this._wheelPt = normPt(el, e.clientX, e.clientY, this.frameWidth, this.frameHeight);
      this._wheelTsAbs = absNow();
      if (typeof this._raf === "function") {
        if (!this._wheelRafId) this._wheelRafId = this._raf(() => this._flushWheel());
      } else {
        this._flushWheel();
      }
    }, { passive: false });

    const onKey = (down) => (e) => {
      const code = e.code || e.key;
      const keyLower = typeof e.key === "string" ? e.key.toLowerCase() : "";
      if (down) {
        if (this.audio && !this.audio.isMuted()) this.audio.unlock();
        if (e.key === "Meta" && this.isMac) {
          if (!this._heldKeys.has(code) && !this._deferredMeta) {
            this._deferredMeta = { code, ks: SPECIAL_KEYSYMS.Meta };
          }
          return;
        }
        const isPasteShortcut = this.clipboardPasteShortcut && keyLower === "v" &&
          ((this.isMac && e.metaKey && !e.ctrlKey && !e.altKey) || (!this.isMac && e.ctrlKey && !e.metaKey && !e.altKey));
        if (isPasteShortcut) {
          if (this._deferredMeta) {
            this._suppressedUpCodes.add(this._deferredMeta.code);
            this._deferredMeta = null;
          }
          this._suppressedUpCodes.add(code);
          return;
        }
        if (this._deferredMeta) {
          const dm = this._deferredMeta;
          this._deferredMeta = null;
          this._heldKeys.set(dm.code, dm.ks);
          this.sendInput({ t: "k", ks: dm.ks, d: true });
        }
        this._echo?.onKeyDown(e);
        const ks = mapKeysym(e.key);
        if (ks !== null) {
          e.preventDefault();
          this._heldKeys.set(code, ks);
          this.sendInput({ t: "k", ks, d: true });
        }
      } else {
        if (this._deferredMeta && this._deferredMeta.code === code) {
          this._deferredMeta = null;
          return;
        }
        if (this._suppressedUpCodes.delete(code)) return;
        const heldKs = this._heldKeys.get(code);
        if (heldKs !== undefined) {
          this._heldKeys.delete(code);
          e.preventDefault();
          this.sendInput({ t: "k", ks: heldKs, d: false });
          return;
        }
        const ks = mapKeysym(e.key);
        if (ks !== null) {
          e.preventDefault();
          this.sendInput({ t: "k", ks, d: false });
        }
      }
    };
    on("keydown", onKey(true));
    on("keyup", onKey(false));
    on("paste", (e) => {
      this._echo?.clear(false);
      const text = e.clipboardData?.getData("text/plain");
      if (text) { e.preventDefault(); this.sendInput({ t: "paste", text }); }
    });
    on("copy", (e) => {
      if (this._lastClipboardText && e.clipboardData) {
        e.clipboardData.setData("text/plain", this._lastClipboardText);
        e.preventDefault();
      }
    });
    on("blur", () => this._releaseAllInput());
    on("contextmenu", (e) => e.preventDefault());

    if (this._win && typeof this._win.addEventListener === "function") {
      const onWinBlur = () => this._releaseAllInput();
      this._win.addEventListener("blur", onWinBlur);
      this._winListeners.push(["blur", onWinBlur]);
    }
  }

  _bindVisibility() {
    if (!this._doc || typeof this._doc.addEventListener !== "function") return;
    const onVis = () => {
      if (this._destroyed) return;
      if (this._doc.hidden) {
        this._releaseAllInput();
        if (this.disconnectWhenHidden) {
          this._hiddenDisconnected = true;
          this.disconnect();
        } else {
          this._pausedHidden = true;
          this.worker.postMessage({ type: "pause" });
        }
      } else {
        if (this._hiddenDisconnected) {
          this._hiddenDisconnected = false;
          this.connect();
        } else if (this._pausedHidden) {
          this._pausedHidden = false;
          this.worker.postMessage({ type: "resume" });
        }
      }
    };
    this._doc.addEventListener("visibilitychange", onVis);
    this._docListeners.push(["visibilitychange", onVis]);
  }

  _bindResize(ResizeObserverImpl) {
    const schedule = () => {
      if (this._destroyed) return;
      if (this._resizeTimer) clearTimeout(this._resizeTimer);
      this._resizeTimer = setTimeout(() => {
        this._resizeTimer = 0;
        const r = this.canvas.getBoundingClientRect?.();
        if (!r || r.width < 16 || r.height < 16) return;
        const w = Math.max(320, Math.min(3840, Math.round(r.width) & ~1));
        const h = Math.max(240, Math.min(2160, Math.round(r.height) & ~1));
        const key = `${w}x${h}`;
        if (key !== this._lastResizeKey) { this._lastResizeKey = key; this.sendResize(w, h); }
      }, this.resizeDebounceMs);
    };
    this._scheduleAutoResize = schedule;
    if (typeof ResizeObserverImpl === "function") {
      try { this._ro = new ResizeObserverImpl(schedule); this._ro.observe(this.canvas); } catch {}
    }
    if (this._win && typeof this._win.addEventListener === "function") {
      this._winResize = schedule;
      this._win.addEventListener("resize", schedule, { passive: true });
    }
  }

  _maybeSampleBarcode() {
    if (!this.barcodeDetect || this._barcodeState === "off" || this._barcodeInflight || this._destroyed) return;
    if (this.frameWidth < BARCODE_X + BARCODE_W || this.frameHeight < BARCODE_Y + BARCODE_H) return;
    this._barcodeInflight = true;
    this.captureRegion(BARCODE_X, BARCODE_Y, BARCODE_W, BARCODE_H).then((cap) => {
      this._barcodeInflight = false;
      if (this._destroyed || !cap?.imageData?.data) return;
      const bc = decodeBarcodeRGBA(cap.imageData.data);
      if (bc) {
        this._barcodeState = "on";
        this._barcodeValid++;
        this._barcodeLastIdx = bc.frameIdx;
        const nowWall = absNow(), nowWhole = Math.floor(nowWall), nowFrac = nowWall - nowWhole;
        const diffWhole = ((nowWhole >>> 0) - bc.wallMsU32) | 0;
        const e2eMs = diffWhole + (nowFrac - bc.subMs);
        if (e2eMs >= -5 && e2eMs < 5000) {
          this._e2eSamples.push(Math.max(0, e2eMs));
          if (this._e2eSamples.length > 600) this._e2eSamples.shift();
        }
        this._mergeStats({});
      } else {
        this._barcodeAttempts++;
        if (this._barcodeState === "probe" && this._barcodeAttempts >= 3) this._barcodeState = "off";
        else if (this._barcodeState === "on") this._barcodeInvalid++;
      }
    }, () => { this._barcodeInflight = false; });
  }

  _onWorkerMsg(m) {
    if (!m || this._destroyed) return;
    if (m.type === "stats" && m.stats) {
      if (m.stats.width && m.stats.height) { this.frameWidth = m.stats.width; this.frameHeight = m.stats.height; }
      this._mergeStats(m.stats);
      this.onStats?.(this._stats);
    } else if (m.type === "timewarp" && m.tw) {
      this._mergeStats(m.tw);
      this.onStats?.(this._stats);
    } else if (m.type === "state") {
      if (m.state === "reconnecting" || m.state === "disconnected" || (m.state === "connecting" && this._wasConnected)) {
        this.audio?.reset();
      }
      if (m.state === "connected") this._wasConnected = true;
      this._mergeStats({
        state: m.state,
        transport: m.transport || this._stats.transport,
        codec: m.codec || this._stats.codec,
        ...(m.detail !== undefined ? { lastError: m.detail } : {}),
        ...(m.natType !== undefined ? { natType: m.natType } : {}),
        ...(m.publicAddr !== undefined ? { publicAddr: m.publicAddr } : {}),
      });
      if (this.autoResize && m.state === "connected") { this._lastResizeKey = ""; this._scheduleAutoResize?.(); }
      this.onState?.(m);
    } else if (m.type === "framePainted" && m.info) {
      if (m.info.width && m.info.height) { this.frameWidth = m.info.width; this.frameHeight = m.info.height; }
      this._echo?.onServerFrame();
      this._maybeSampleBarcode();
      if (m.info.timewarpActive !== undefined) {
        this._mergeStats({ timewarpActive: m.info.timewarpActive, reconcileErrorPx: m.info.reconcileErrorPx ?? this._stats.reconcileErrorPx });
      }
      this.onFramePainted?.(m.info);
    } else if (m.type === "cursor09") {
      this._applyCursor09(m);
    } else if (m.type === "cursor" && m.msg) {
      const c = m.msg;
      if (c.png && this.canvas.style) {
        this.canvas.style.cursor = `url(data:image/png;base64,${c.png}) ${c.hx ?? c.x ?? 0} ${c.hy ?? c.y ?? 0}, auto`;
        this._cursorUpdates++;
        this._mergeStats({});
      }
      this.onCursor?.(c);
    } else if (m.type === "clip") {
      if (m.text) {
        this._clipboardUpdates++;
        this._lastClipboardText = m.text;
        this._mergeStats({});
      }
      this.onClipboard?.(m.text, m.msg);
    } else if (m.type === "audio") {
      this.audio?.enqueue(m);
      this.onAudio?.(m);
    } else if (m.type === "snapshotRegionResult") {
      const p = this._regions.get(m.id);
      if (!p) return;
      this._regions.delete(m.id);
      if (m.error) p.reject(new Error(m.error));
      else {
        const d = new Uint8ClampedArray(m.buffer);
        const imageData = typeof ImageData === "function" ? new ImageData(d, m.w, m.h) : { data: d, width: m.w, height: m.h };
        p.resolve({ x: m.x, y: m.y, w: m.w, h: m.h, frameWidth: m.frameWidth, frameHeight: m.frameHeight, imageData });
      }
    }
  }

  _unbindResize() {
    if (this._resizeTimer) { clearTimeout(this._resizeTimer); this._resizeTimer = 0; }
    if (this._ro) { try { this._ro.disconnect(); } catch {} this._ro = null; }
    if (this._winResize && this._win && typeof this._win.removeEventListener === "function") {
      this._win.removeEventListener("resize", this._winResize); this._winResize = null;
    }
    this._scheduleAutoResize = null;
  }

  setAutoResize(enabled) {
    const next = Boolean(enabled);
    if (this.autoResize === next) return;
    this.autoResize = next;
    if (next) {
      this._lastResizeKey = "";
      this._bindResize(this._ResizeObserverImpl);
      if (this._stats.state === "connected") this._scheduleAutoResize?.();
    } else {
      this._unbindResize();
    }
  }

  updateConnection({ wsUrl, wtCertHashUrl, token } = {}) {
    if (token !== undefined) this.token = String(token || "");
    if (wsUrl !== undefined) this._rawWsUrl = wsUrl || "";
    if (wtCertHashUrl !== undefined) this._rawWtCertHashUrl = wtCertHashUrl || "";
    const tokenOpts = { allowCrossOrigin: this._allowCrossOriginToken };
    this.wsUrl = appendToken(this._rawWsUrl, this.token, tokenOpts);
    this.wtCertHashUrl = appendToken(this._rawWtCertHashUrl, this.token, tokenOpts);
    this.fecWasmUrl = appendToken(this._rawFecWasmUrl, this.token, tokenOpts);
    this.clipboardUrl = appendToken(this._rawClipboardUrl, this.token, tokenOpts);
  }

  connect() { if (!this._destroyed) this.worker.postMessage({ type: "connect", wsUrl: this.wsUrl, wtCertHashUrl: this.wtCertHashUrl }); }
  disconnect() { this._echo?.clear(false); if (!this._destroyed) this.worker.postMessage({ type: "disconnect" }); }
  requestKeyframe() { if (!this._destroyed) this.worker.postMessage({ type: "kf" }); }
  setScrollTimewarp(enabled) {
    this.scrollTimewarp = Boolean(enabled);
    this._mergeStats({ scrollTimewarp: this.scrollTimewarp, ...(this.scrollTimewarp ? {} : { timewarpActive: false, timewarpDx: 0, timewarpDy: 0 }) });
    if (!this._destroyed) this.worker.postMessage({ type: "setTimewarp", enabled: this.scrollTimewarp });
  }
  isScrollTimewarpEnabled() { return this.scrollTimewarp; }
  cancelScrollTimewarp() { if (!this._destroyed) this.worker.postMessage({ type: "cancelTimewarp" }); }
  setLocalEcho(enabled) {
    this.localEcho = Boolean(enabled);
    this._echo?.setEnabled(this.localEcho);
    this._mergeStats({});
  }
  isLocalEchoEnabled() { return this.localEcho; }
  sendInput(ev, meta = null) {
    if (this._destroyed || !ev) return;
    this.onInput?.(ev);
    const msg = { type: "input", event: ev };
    if (meta?.scrollSeq > 0) { msg.scrollSeq = meta.scrollSeq; msg.tsAbs = meta.tsAbs || 0; }
    this.worker.postMessage(msg);
  }
  sendResize(w, h) {
    if (this._destroyed || !(w > 0) || !(h > 0)) return;
    const rw = Math.max(320, Math.min(3840, Math.round(w) & ~1));
    const rh = Math.max(240, Math.min(2160, Math.round(h) & ~1));
    this.worker.postMessage({ type: "resize", w: rw, h: rh });
  }
  sendClipboard(text) { if (!this._destroyed) this.worker.postMessage({ type: "clip", text: String(text ?? "") }); }
  setMuted(muted) { this.audio?.setMuted(muted); this._mergeStats({}); }
  isMuted() { return this.audio ? this.audio.isMuted() : true; }
  getStats() { return this._stats; }

  captureRegion(x, y, w, h) {
    if (this._destroyed) return Promise.reject(new Error("destroyed"));
    const id = this._nextId++;
    return new Promise((resolve, reject) => { this._regions.set(id, { resolve, reject }); this.worker.postMessage({ type: "snapshotRegion", id, x, y, w, h }); });
  }

  destroy() {
    if (this._destroyed) return;
    this._destroyed = true;
    if (this._wheelRafId && typeof this._caf === "function") { this._caf(this._wheelRafId); this._wheelRafId = 0; }
    if (this._resizeTimer) { clearTimeout(this._resizeTimer); this._resizeTimer = 0; }
    if (this._ro) { try { this._ro.disconnect(); } catch {} this._ro = null; }
    if (this._winResize && this._win && typeof this._win.removeEventListener === "function") {
      this._win.removeEventListener("resize", this._winResize); this._winResize = null;
    }
    for (const [t, fn, o] of this._listeners) this.canvas.removeEventListener(t, fn, o);
    this._listeners.length = 0;
    if (this._win && typeof this._win.removeEventListener === "function") {
      for (const [t, fn] of this._winListeners) this._win.removeEventListener(t, fn);
    }
    this._winListeners.length = 0;
    if (this._doc && typeof this._doc.removeEventListener === "function") {
      for (const [t, fn] of this._docListeners) this._doc.removeEventListener(t, fn);
    }
    this._docListeners.length = 0;
    this._heldKeys.clear();
    this._deferredMeta = null;
    this._suppressedUpCodes.clear();
    this._capturedPointers.clear();
    for (const { reject } of this._regions.values()) reject(new Error("destroyed"));
    this._regions.clear();
    this._cursorCache.clear();
    this._curCanvas = null;
    this._curSrcCanvas = null;
    this._echo?.destroy(); this._echo = null;
    this.audio?.destroy(); this.audio = null;
    try { this.worker.postMessage({ type: "destroy" }); this.worker.terminate(); } catch {}
  }
}

export { PulseVideoClient as RhageClient };
export default PulseVideoClient;
