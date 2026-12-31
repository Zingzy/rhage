// Pulse Canonical WebCodecs Worker — H.264/HEVC 4:4:4 & 4:2:0, Auto QUIC/WS + Watchdog, 0x53 FEC, 0x09 Cursor, 0x04 Audio
export const MAGIC_VIDEO_06 = 0x06, HEADER_SIZE_06 = 32, DEFAULT_CODEC = "avc1.F40028", KF_COOLDOWN_MS = 600;
export const FLAG_IS_KEY = 0x01, FLAG_IS_PAINTOVER = 0x02, FLAG_IS_444 = 0x04;
export const MAGIC_AUDIO_04 = 0x04, HEADER_SIZE_04 = 20, AUDIO_CODEC_PCM16 = 1, AUDIO_CODEC_OPUS = 2;
export const MAGIC_CURSOR_09 = 0x09, HEADER_SIZE_09 = 13, CURSOR_MAX_DIM = 256, DEFAULT_MAX_TIMEWARP_PX = 200;
export const MAGIC_FEC_53 = 0x53, HEADER_SIZE_53 = 20, FEC_FLAG_KEY = 0x01, FEC_FLAG_PARITY = 0x02, FEC_FLAG_UDP = 0x04, FEC_FLAG_MULTI = 0x08;
export const WT_FETCH_TIMEOUT_MS = 2500, WT_READY_TIMEOUT_MS = 4000, DEFAULT_WATCHDOG_MS = 6000, DEFAULT_PING_MS = 2000;
const defaultNow = () => (typeof performance !== "undefined" ? performance.now() : Date.now());
const absNow = () => (typeof performance !== "undefined" ? (performance.timeOrigin || 0) + performance.now() : Date.now());
const clampVal = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v);
const toU8 = (b) => (b instanceof Uint8Array ? b : b instanceof ArrayBuffer ? new Uint8Array(b) : ArrayBuffer.isView(b) ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength) : null);
const isWholeAB = (u8) => Boolean(u8 && u8.buffer instanceof ArrayBuffer && u8.byteOffset === 0 && u8.byteLength === u8.buffer.byteLength);
const textEnc = new TextEncoder(), textDec = new TextDecoder();
const GF_EXP = new Uint8Array(512), GF_LOG = new Uint8Array(256), GF_MUL = new Uint8Array(65536);
for (let i = 0, x = 1; i < 255; i++) { GF_EXP[i] = GF_EXP[i + 255] = x; GF_LOG[x] = i; x <<= 1; if (x & 0x100) x ^= 0x11d; }
GF_EXP[510] = GF_EXP[0]; GF_EXP[511] = GF_EXP[1];
for (let a = 1; a < 256; a++) { const r = a << 8, la = GF_LOG[a]; for (let b = 1; b < 256; b++) GF_MUL[r | b] = GF_EXP[la + GF_LOG[b]]; }
const gfInv = (a) => (a ? GF_EXP[255 - GF_LOG[a & 0xff]] : 0);
export const cauchyCoeff = (r, c) => { const xj = r & 63; if (!xj) return 1; const yi = 64 + (c % 192); return GF_MUL[(yi << 8) | gfInv(xj ^ yi)]; };
function gfXorMul(dst, dOff, src, sOff, coef, len) { if (!coef || len <= 0) return; if (coef === 1) { for (let i = 0; i < len; i++) dst[dOff + i] ^= src[sOff + i]; return; } const row = (coef & 0xff) << 8; for (let i = 0; i < len; i++) dst[dOff + i] ^= GF_MUL[row | src[sOff + i]]; }
function gfInvert(mat, e) {
  const s = 32, aug = new Uint8Array(e * s), inv = new Uint8Array(e * e);
  for (let r = 0; r < e; r++) { for (let c = 0; c < e; c++) aug[r * s + c] = mat[r * e + c]; aug[r * s + e + r] = 1; }
  for (let col = 0; col < e; col++) { let piv = col; while (piv < e && !aug[piv * s + col]) piv++; if (piv === e) throw new Error("singular_cauchy"); if (piv !== col) for (let j = 0; j < 2 * e; j++) { const t = aug[col * s + j]; aug[col * s + j] = aug[piv * s + j]; aug[piv * s + j] = t; } const invRow = gfInv(aug[col * s + col]) << 8; for (let j = 0; j < 2 * e; j++) aug[col * s + j] = GF_MUL[invRow | aug[col * s + j]]; for (let r = 0; r < e; r++) if (r !== col && aug[r * s + col]) { const fRow = aug[r * s + col] << 8; for (let j = 0; j < 2 * e; j++) aug[r * s + j] ^= GF_MUL[fRow | aug[col * s + j]]; } }
  for (let r = 0; r < e; r++) for (let c = 0; c < e; c++) inv[r * e + c] = aug[r * s + e + c];
  return inv;
}
export function cauchyEncodeParity(input, k, m) {
  const d = toU8(input); if (!d?.byteLength || k <= 0 || m < 0 || m > 16 || k + m > 32) throw new Error("bad_fec_params");
  const shardLen = Math.ceil(d.byteLength / k), parity = new Uint8Array(m * shardLen);
  for (let r = 0; r < m; r++) for (let c = 0; c < k && c * shardLen < d.byteLength; c++) gfXorMul(parity, r * shardLen, d, c * shardLen, cauchyCoeff(r, c), Math.min(shardLen, d.byteLength - c * shardLen));
  return { parity, shardLen };
}
export function cauchyRecover(shardsIn, presentMask, shardLen, k, m) {
  const shards = toU8(shardsIn), mask = presentMask >>> 0, out = new Uint8Array(k * shardLen), lost = [], pres = [], usedP = [];
  for (let c = 0; c < k; c++) { if ((mask >>> c) & 1) { out.set(shards.subarray(c * shardLen, (c + 1) * shardLen), c * shardLen); pres.push(c); } else lost.push(c); }
  if (!lost.length) return out;
  for (let r = 0; r < m && usedP.length < lost.length; r++) if ((mask >>> (k + r)) & 1) usedP.push(r);
  if (usedP.length < lost.length) throw new Error("insufficient_shards");
  const e = lost.length;
  if (e === 1 && usedP[0] === 0) { const dOff = lost[0] * shardLen; out.set(shards.subarray(k * shardLen, (k + 1) * shardLen), dOff); for (const j of pres) gfXorMul(out, dOff, shards, j * shardLen, 1, shardLen); return out; }
  const aMat = new Uint8Array(e * e); for (let r = 0; r < e; r++) for (let c = 0; c < e; c++) aMat[r * e + c] = cauchyCoeff(usedP[r], lost[c]);
  const aInv = gfInvert(aMat, e);
  for (let b = 0; b < e; b++) { const dOff = lost[b] * shardLen; for (let a = 0; a < e; a++) gfXorMul(out, dOff, shards, (k + usedP[a]) * shardLen, aInv[b * e + a], shardLen); for (const j of pres) { let acc = 0; for (let a = 0; a < e; a++) acc ^= GF_MUL[(aInv[b * e + a] << 8) | cauchyCoeff(usedP[a], j)]; gfXorMul(out, dOff, shards, j * shardLen, acc, shardLen); } }
  return out;
}
export function parseFecShard53(buf) {
  const u8 = toU8(buf); if (!u8 || u8.byteLength < HEADER_SIZE_53 || u8[0] !== MAGIC_FEC_53) return null;
  const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength), flags = u8[1], k = u8[2], m = u8[3], shardIdx = u8[4], reserved = u8[5], shardLen = dv.getUint16(6, true);
  if (!k || m > 16 || k + m > 32 || shardIdx >= k + m || !shardLen || HEADER_SIZE_53 + shardLen > u8.byteLength) return null;
  const multi = (flags & FEC_FLAG_MULTI) !== 0, blockIdx = multi ? (reserved & 0x0f) : 0, blockCount = multi ? ((reserved >>> 4) & 0x0f) + 1 : 1;
  return blockIdx >= blockCount ? null : { magic: MAGIC_FEC_53, flags, isKey: (flags & FEC_FLAG_KEY) !== 0, isParity: (flags & FEC_FLAG_PARITY) !== 0, k, m, shardIdx, blockIdx, blockCount, shardLen, epoch: dv.getUint32(8, true), frameId: dv.getUint32(12, true), origLen: dv.getUint32(16, true), payload: u8.subarray(HEADER_SIZE_53, HEADER_SIZE_53 + shardLen) };
}
export class CauchyFecReassembler {
  constructor(opts = {}) { Object.assign(this, { maxInflight: opts.maxInflight ?? 24, fecWasm: opts.fecWasm || null, _inflight: new Map(), _done: false, _doneEp: 0, _doneFid: 0, recovered: 0, wasmRecoveries: 0, completed: 0, shardsReceived: 0 }); }
  setFecWasm(w) { this.fecWasm = w || null; }
  reset() { this._inflight.clear(); this._done = false; this._doneEp = this._doneFid = 0; }
  _isStale(ep, fid) { return this._done && (ep !== this._doneEp ? ep < this._doneEp : ((fid - this._doneFid) | 0) <= 0); }
  _recoverBlock(shards, mask, shardLen, k, m) {
    const w = this.fecWasm, outBytes = k * shardLen, totalBytes = (k + m) * shardLen;
    if (w) try {
      if (typeof w.recover === "function") { const r = w.recover(shards, mask >>> 0, shardLen, k, m); if (r && r.byteLength >= outBytes) return { data: toU8(r).subarray(0, outBytes), usedWasm: true }; }
      else if (w.memory && typeof (w.cauchy_recover || w.pulse_cauchy_recover) === "function" && typeof (w.blood_alloc || w.alloc || w.malloc) === "function") {
        const alloc = w.blood_alloc || w.alloc || w.malloc, free = w.blood_free || w.free, fn = w.cauchy_recover || w.pulse_cauchy_recover; let inP = 0, outP = 0;
        try { inP = alloc(totalBytes, 16) >>> 0; outP = alloc(outBytes, 16) >>> 0; if (inP && outP) { new Uint8Array(w.memory.buffer, inP, totalBytes).set(shards.subarray(0, totalBytes)); if (Number(fn(inP, totalBytes, mask >>> 0, shardLen >>> 0, k >>> 0, m >>> 0, outP, outBytes)) === outBytes) { const copy = new Uint8Array(outBytes); copy.set(new Uint8Array(w.memory.buffer, outP, outBytes)); return { data: copy, usedWasm: true }; } } }
        finally { if (free) { if (inP) free(inP, totalBytes); if (outP) free(outP, outBytes); } }
      }
    } catch { this.fecWasm = null; }
    return { data: cauchyRecover(shards, mask, shardLen, k, m), usedWasm: false };
  }
  ingest(buf) {
    const h = parseFecShard53(buf); if (!h || h.origLen === 0 || h.origLen > 16777216) return null;
    this.shardsReceived++; if (this._isStale(h.epoch, h.frameId)) return null;
    const key = `${h.epoch}:${h.frameId}`; let fb = this._inflight.get(key);
    if (!fb) { if (this._inflight.size >= this.maxInflight) this._inflight.delete(this._inflight.keys().next().value); fb = { epoch: h.epoch, frameId: h.frameId, origLen: h.origLen, blockCount: h.blockCount, done: 0, usedFec: false, usedWasm: false, blocks: new Array(h.blockCount).fill(null) }; this._inflight.set(key, fb); }
    if (fb.blockCount !== h.blockCount || fb.origLen !== h.origLen) return null;
    const bb = fb.blocks[h.blockIdx] || (fb.blocks[h.blockIdx] = { k: h.k, m: h.m, shardLen: h.shardLen, mask: 0, cnt: 0, flat: new Uint8Array((h.k + h.m) * h.shardLen), done: false, rec: null }), bit = (1 << h.shardIdx) >>> 0;
    if (bb.done || bb.k !== h.k || bb.m !== h.m || bb.shardLen !== h.shardLen || (bb.mask & bit)) return null;
    bb.flat.set(h.payload, h.shardIdx * bb.shardLen); bb.mask = (bb.mask | bit) >>> 0; if (++bb.cnt < bb.k) return null;
    const dataMask = bb.k === 32 ? 0xffffffff : ((1 << bb.k) - 1) >>> 0;
    if ((bb.mask & dataMask) === dataMask) bb.rec = bb.flat.slice(0, bb.k * bb.shardLen); else { const r = this._recoverBlock(bb.flat, bb.mask, bb.shardLen, bb.k, bb.m); bb.rec = r.data; fb.usedFec = true; fb.usedWasm = fb.usedWasm || r.usedWasm; }
    bb.done = true; bb.flat = null; if (++fb.done < fb.blockCount) return null;
    let totalRecovered = 0; for (let b = 0; b < fb.blockCount; b++) totalRecovered += fb.blocks[b].rec.byteLength;
    if (fb.origLen > totalRecovered) { this._inflight.delete(key); return null; }
    const frame = new Uint8Array(fb.origLen);
    for (let b = 0, off = 0; b < fb.blockCount && off < fb.origLen; b++) { const t = Math.min(fb.blocks[b].rec.byteLength, fb.origLen - off); frame.set(fb.blocks[b].rec.subarray(0, t), off); off += t; }
    this._inflight.delete(key); this.completed++; if (fb.usedFec) { this.recovered++; if (fb.usedWasm) this.wasmRecoveries++; }
    if (!this._done || (fb.epoch !== this._doneEp ? fb.epoch > this._doneEp : ((fb.frameId - this._doneFid) | 0) > 0)) { this._done = true; this._doneEp = fb.epoch; this._doneFid = fb.frameId; }
    for (const [kOld, old] of this._inflight) if (this._isStale(old.epoch, old.frameId)) this._inflight.delete(kOld);
    return { frame, usedFec: fb.usedFec, usedWasm: fb.usedWasm, epoch: fb.epoch, frameId: fb.frameId };
  }
}
export async function loadOptionalFecWasm(url, fetchImpl = globalThis.fetch) {
  if (!url || typeof fetchImpl !== "function" || typeof WebAssembly === "undefined") return null;
  const ac = typeof AbortController === "function" ? new AbortController() : null, t = ac ? setTimeout(() => ac.abort(), 3000) : 0;
  try { const res = await fetchImpl(url, { cache: "no-store", ...(ac ? { signal: ac.signal } : {}) }); const ex = res?.ok ? (await WebAssembly.instantiate(await res.arrayBuffer(), {}))?.instance?.exports || null : null; if (typeof ex?.__wasm_call_ctors === "function") ex.__wasm_call_ctors(); return ex; } catch { return null; } finally { if (t) clearTimeout(t); }
}
export function parseCertHash(input) {
  if (!input) return null; const u8 = toU8(input); if (u8) return u8.byteLength === 32 ? u8 : null;
  if (typeof input !== "string") return null; const s = input.trim(), hex = s.replace(/^sha-?256:/i, "").replace(/[:\s-]/g, "");
  if (/^[0-9a-fA-F]{64}$/.test(hex)) { const out = new Uint8Array(32); for (let i = 0; i < 32; i++) out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16); return out; }
  try { const b64 = s.replace(/-/g, "+").replace(/_/g, "/"), raw = typeof atob === "function" ? Uint8Array.from(atob(b64), (c) => c.charCodeAt(0)) : (typeof Buffer !== "undefined" ? new Uint8Array(Buffer.from(b64, "base64")) : null); return raw?.byteLength === 32 ? raw : null; } catch { return null; }
}
export function parseAudioPacket04(buf, { zeroCopy = true } = {}) {
  const u8 = toU8(buf); if (!u8 || u8.byteLength < HEADER_SIZE_04 || u8[0] !== MAGIC_AUDIO_04) return null;
  const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength), codec = u8[1], channels = u8[2], frameMs = u8[3], sampleRate = dv.getUint32(4, true), seq = dv.getUint32(8, true), serverPtsUs = dv.getBigUint64(12, true);
  if ((codec !== AUDIO_CODEC_PCM16 && codec !== AUDIO_CODEC_OPUS) || !channels || channels > 8 || !frameMs || sampleRate < 8000 || sampleRate > 384000) return null;
  const byteLength = u8.byteLength - HEADER_SIZE_04, canZeroCopy = Boolean(zeroCopy && isWholeAB(u8)), buffer = canZeroCopy ? u8.buffer : u8.slice(HEADER_SIZE_04).buffer;
  return { magic: MAGIC_AUDIO_04, codec, channels, frameMs, sampleRate, seq, serverPtsUs, byteOffset: canZeroCopy ? HEADER_SIZE_04 : 0, byteLength, buffer, transfer: [buffer], zeroCopy: canZeroCopy };
}
export function parseCursorPacket09(buf, { zeroCopy = true } = {}) {
  const u8 = toU8(buf); if (!u8 || u8.byteLength < HEADER_SIZE_09 || u8[0] !== MAGIC_CURSOR_09) return null;
  const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength), hotX = dv.getUint16(1, true), hotY = dv.getUint16(3, true), w = dv.getUint16(5, true), h = dv.getUint16(7, true), hash = dv.getUint32(9, true), byteLength = u8.byteLength - HEADER_SIZE_09;
  if (!w || !h || w > CURSOR_MAX_DIM || h > CURSOR_MAX_DIM || hotX >= w || hotY >= h || (byteLength !== 0 && byteLength !== w * h * 4)) return null;
  const canZeroCopy = Boolean(zeroCopy && byteLength > 0 && isWholeAB(u8)), buffer = byteLength === 0 ? null : (canZeroCopy ? u8.buffer : u8.slice(HEADER_SIZE_09).buffer);
  return { magic: MAGIC_CURSOR_09, hotX, hotY, w, h, hash, byteOffset: canZeroCopy ? HEADER_SIZE_09 : 0, byteLength, buffer, transfer: buffer ? [buffer] : [], zeroCopy: canZeroCopy };
}
export function parseVideoFrame06(buf) {
  const u8 = toU8(buf); if (!u8 || u8.byteLength < HEADER_SIZE_06 || u8[0] !== MAGIC_VIDEO_06) return null;
  const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength), flags = u8[1], crfQ4 = dv.getUint16(30, true);
  return { magic: MAGIC_VIDEO_06, flags, isKey: (flags & FLAG_IS_KEY) !== 0, isPaintover: (flags & FLAG_IS_PAINTOVER) !== 0, is444: (flags & FLAG_IS_444) !== 0, width: dv.getUint16(2, true), height: dv.getUint16(4, true), epoch: dv.getUint32(6, true), fid: dv.getUint32(10, true), serverPtsUs: dv.getBigUint64(14, true), grabConvUs: dv.getUint32(22, true), encUs: dv.getUint32(26, true), crfQ4, crf: crfQ4 / 16, totalBytes: u8.byteLength, payload: u8.subarray(HEADER_SIZE_06) };
}
export async function selectDecoderConfig(requestedCodec, VideoDecoderImpl = globalThis.VideoDecoder) {
  if (!VideoDecoderImpl) return { ok: false, detail: "WebCodecs VideoDecoder unavailable (requires secure HTTPS context or supported browser)" };
  if (typeof VideoDecoderImpl.isConfigSupported !== "function") return { ok: true, config: { codec: requestedCodec, optimizeForLatency: true }, codec: requestedCodec, accel: "no-preference" };
  const cands = requestedCodec.startsWith("hvc1.") ? [requestedCodec, "hev1." + requestedCodec.slice(5)] : requestedCodec.startsWith("hev1.") ? [requestedCodec, "hvc1." + requestedCodec.slice(5)] : [requestedCodec];
  for (const accel of ["prefer-hardware", "no-preference", "prefer-software"]) for (const codec of cands) { try { const config = { codec, hardwareAcceleration: accel, optimizeForLatency: true }; if ((await VideoDecoderImpl.isConfigSupported(config))?.supported) return { ok: true, config, codec, accel }; } catch {} }
  return { ok: false, detail: `Unsupported WebCodecs codec: ${requestedCodec}` };
}
export async function probeCodecCapabilities(VideoDecoderImpl = globalThis.VideoDecoder) {
  if (!VideoDecoderImpl) return { supported: false, h264_444: false, hevc_444: false, h264_420: false, detail: "WebCodecs VideoDecoder unavailable (requires secure HTTPS context or supported browser)" };
  if (typeof VideoDecoderImpl.isConfigSupported !== "function") return { supported: true, h264_444: true, hevc_444: false, h264_420: true };
  const [a, b, c] = await Promise.all([selectDecoderConfig("avc1.F40028", VideoDecoderImpl), selectDecoderConfig("hvc1.4.10.L120.90", VideoDecoderImpl), selectDecoderConfig("avc1.640028", VideoDecoderImpl)]);
  const supported = Boolean(a.ok || b.ok || c.ok);
  return { supported, h264_444: a.ok, hevc_444: b.ok, h264_420: c.ok, detail: supported ? "" : "No supported H.264/HEVC WebCodecs decoder available" };
}
export class PulseVideoPipeline {
  constructor(opts = {}) {
    const canvas = opts.canvas || null;
    Object.assign(this, {
      canvas, ctx: canvas ? canvas.getContext("2d", { alpha: false, desynchronized: true }) : null,
      sendControl: opts.sendControl || null, onFramePainted: opts.onFramePainted || null, onAudio: opts.onAudio || null, onCursor: opts.onCursor || null, onTimewarp: opts.onTimewarp || null, onState: opts.onState || null,
      VideoDecoderImpl: opts.VideoDecoderImpl !== undefined ? opts.VideoDecoderImpl : (globalThis.VideoDecoder || null), EncodedVideoChunkImpl: opts.EncodedVideoChunkImpl !== undefined ? opts.EncodedVideoChunkImpl : (globalThis.EncodedVideoChunk || null),
      raf: opts.requestAnimationFrameImpl || globalThis.requestAnimationFrame?.bind(globalThis) || null, caf: opts.cancelAnimationFrameImpl || globalThis.cancelAnimationFrame?.bind(globalThis) || null,
      now: opts.now || defaultNow, kfCooldownMs: opts.kfCooldownMs ?? KF_COOLDOWN_MS, codec: opts.codec || DEFAULT_CODEC, profile: "high444", transport: opts.transport || "ws",
      width: canvas?.width || 1280, height: canvas?.height || 720, fps: 60, is444: true, state: "idle", decoderAccel: "", lastError: "",
      scrollTimewarp: Boolean(opts.scrollTimewarp), requireVerifiedRect: opts.requireVerifiedRect !== false, maxTimewarpPx: opts.maxTimewarpPx ?? DEFAULT_MAX_TIMEWARP_PX, rttEstimateMs: opts.rttEstimateMs || 0,
      fec: new CauchyFecReassembler({ fecWasm: opts.fecWasm || null }), audioFrames: 0, decoder: null, decoderCodec: "", _configuring: false, _configGen: 0, _preConfigQueue: [], _capsCache: null, _destroyed: false,
      needKey: true, lastEpoch: -1, lastFid: -1, lastKfReqAt: -1e9, chunkSeq: 0, pending: new Map(), frameQueue: [], rafId: 0, lastPointerAt: -1e9, paintSamples: [], wireSamples: [], lastPaintAt: 0, decodeMs: 0, skips: 0, framesPainted: 0, keyframes: 0, paintovers: 0, crf: 0, srvGrabMs: 0, srvEncMs: 0,
      _baseCanvas: null, _baseCtx: null, _hasBase: false, _twPending: [], _twSentTs: new Map(), _twDx: 0, _twDy: 0, _twDirty: false, _twDecaying: false, _twDecayTimer: 0, _twLastDecayAt: 0, _twLastPaintAt: -1e9, _twAckedSeq: 0, _twHasExplicitAck: false, _twAckSumX: 0, _twAckSumY: 0, _twAckHasActual: false, _lastFrameUnacked: false, _lastServerFrameAt: 0, _twRect: null, _twBlockedDir: 0, _twBlockedUntil: 0, _twLastDir: 0, scrollSeq: 0, scrollOnsetMs: 0, reconcileErrorPx: 0, scrollReconciles: 0,
    });
  }
  setState(s, detail = "") { this.state = s; if (detail) this.lastError = detail; else if (s === "connected") this.lastError = ""; }
  setTransport(t) { this.transport = t || "ws"; }
  setFecWasm(w) { this.fec.setFecWasm(w); }
  setScrollTimewarp(enabled) { this.scrollTimewarp = Boolean(enabled); if (!this.scrollTimewarp) this.cancelTimewarp(true, true); else this.onTimewarp?.(this._twState()); }
  _twActive() { return Boolean(this._twDx || this._twDy || this._twPending.length); }
  _twState() { return { scrollOnsetMs: this.scrollOnsetMs, reconcileErrorPx: this.reconcileErrorPx, timewarpActive: this._twActive(), timewarpDx: Math.round(this._twDx), timewarpDy: Math.round(this._twDy), scrollSeq: this.scrollSeq, scrollReconciles: this.scrollReconciles, scrollTimewarp: this.scrollTimewarp, rttEstimateMs: +this.rttEstimateMs.toFixed(1), scrollRect: this._twRect ? [this._twRect.x, this._twRect.y, this._twRect.w, this._twRect.h] : null }; }
  _twBounds() { return [Math.min(this.maxTimewarpPx, Math.max(32, Math.round(this.width * 0.6))), Math.min(this.maxTimewarpPx, Math.max(32, Math.round(this.height * 0.6)))]; }
  _scheduleRaf() { if (!this.rafId && this.raf) this.rafId = this.raf(() => { this.rafId = 0; this.paintLatest(); }); }
  _clearDecayTimer() { if (this._twDecayTimer) { clearTimeout(this._twDecayTimer); this._twDecayTimer = 0; } }
  _armDecayTimer() { this._clearDecayTimer(); this._twDecayTimer = setTimeout(() => { this._twDecayTimer = 0; if (this._twActive()) { this._twRect = null; if (this._twLastDir) { this._twBlockedDir = this._twLastDir; this._twBlockedUntil = this.now() + 700; } this._twDecaying = true; this._twLastDecayAt = this.now(); this._twDirty = true; this._scheduleRaf(); } }, Math.min(720, Math.max(320, (this.rttEstimateMs || 385) + 140))); }
  _syncBase(vf, w, h) {
    if (!this.scrollTimewarp) return;
    if (!this._baseCanvas) { if (typeof OffscreenCanvas === "function") this._baseCanvas = new OffscreenCanvas(w, h); else if (typeof document !== "undefined") { this._baseCanvas = document.createElement("canvas"); this._baseCanvas.width = w; this._baseCanvas.height = h; } else return; this._baseCtx = this._baseCanvas.getContext("2d", { alpha: false }); }
    else if (this._baseCanvas.width !== w || this._baseCanvas.height !== h) { this._baseCanvas.width = w; this._baseCanvas.height = h; }
    if (this._baseCtx) { this._baseCtx.drawImage(vf, 0, 0); this._hasBase = true; }
  }
  _drawEdgeClamped(src, ox, oy) {
    const ctx = this.ctx, w = this.width, h = this.height, rx = Math.round(ox), ry = Math.round(oy);
    if (!ctx || !src) return; ctx.drawImage(src, 0, 0); if (!rx && !ry) return;
    const { x: x0, y: y0, w: rw, h: rh } = this._twRect && this._twRect.w >= 96 && this._twRect.h >= 64 ? this._twRect : { x: 0, y: 0, w, h };
    ctx.save(); ctx.beginPath(); ctx.rect(x0, y0, rw, rh); ctx.clip(); ctx.drawImage(src, Math.min(w - 1, x0 + 2), ry > 0 ? Math.min(h - 1, y0 + 2) : Math.max(0, y0 + rh - 3), 1, 1, x0, y0, rw, rh); ctx.drawImage(src, x0, y0, rw, rh, x0 + rx, y0 + ry, rw, rh); ctx.restore();
  }
  recordScroll(seq, dx, dy, tsAbs = 0, now = this.now(), px = -1, py = -1) {
    if (!this.scrollTimewarp || !this._hasBase) return false;
    this.scrollSeq = Math.max(this.scrollSeq, seq | 0); this._twSentTs.set(this.scrollSeq, now); if (this._twSentTs.size > 128) this._twSentTs.delete(this._twSentTs.keys().next().value);
    const dirY = Math.sign(dy || 0); if (dirY && dirY === this._twBlockedDir && now < this._twBlockedUntil) return false;
    if (this.requireVerifiedRect) { const r = this._twRect; if (!r || now - r.at > 10000 || r.w < 96 || r.h < 64) return false; if (px >= 0 && py >= 0 && (px * this.width < r.x || px * this.width > r.x + r.w || py * this.height < r.y || py * this.height > r.y + r.h)) return false; }
    const [limX, limY] = this._twBounds(), rawDx = -(dx || 0), rawDy = -(dy || 0), nx = clampVal(this._twDx + rawDx, -limX, limX), ny = clampVal(this._twDy + rawDy, -limY, limY);
    if (dirY) this._twLastDir = dirY;
    this._twPending.push({ seq: this.scrollSeq, dx: nx - this._twDx, dy: ny - this._twDy, rawDx, rawDy, sentAt: now, tsAbs, onsetDone: false }); if (this._twPending.length > 256) this._twPending.shift();
    this._twDx = nx; this._twDy = ny; this._twDecaying = false; this._twDirty = true; this._armDecayTimer();
    if (!this.rafId && !this.frameQueue.length && now - this._twLastPaintAt >= 6) this._paintTimewarp(now); else this._scheduleRaf();
    return true;
  }
  onScrollAck(seq, actualDx, actualDy, now = this.now(), rect = null, moved = undefined) {
    const s = seq | 0; if (s <= 0) return; this._twHasExplicitAck = true; if (s <= this._twAckedSeq) return;
    const hit = this._twPending.find((p) => p.seq === s), sentAt = hit ? hit.sentAt : this._twSentTs.get(s);
    if (sentAt !== undefined) { const rtt = Math.max(0.1, now - sentAt); this.rttEstimateMs = this.rttEstimateMs ? this.rttEstimateMs * 0.7 + rtt * 0.3 : rtt; this._twSentTs.delete(s); }
    this._twAckedSeq = s;
    if (moved === false) { this._twRect = null; if (this._twLastDir) { this._twBlockedDir = this._twLastDir; this._twBlockedUntil = now + 700; } this.cancelTimewarp(true); return; }
    if (Array.isArray(rect) && rect.length === 4) { const rx = clampVal(Math.floor(rect[0]), 0, this.width), ry = clampVal(Math.floor(rect[1]), 0, this.height), rw = clampVal(Math.ceil(rect[2]), 0, this.width - rx), rh = clampVal(Math.ceil(rect[3]), 0, this.height - ry); if (rw >= 96 && rh >= 64) { this._twRect = { x: rx, y: ry, w: rw, h: rh, at: now }; this._twBlockedDir = 0; } }
    const hasPend = this._twPending.some((p) => p.seq <= s);
    if (hasPend && (Number.isFinite(actualDx) || Number.isFinite(actualDy))) { this._twAckSumX += Number(actualDx) || 0; this._twAckSumY += Number(actualDy) || 0; this._twAckHasActual = true; }
    if (hasPend && this._lastFrameUnacked && this._lastServerFrameAt > 0 && now - this._lastServerFrameAt < 150 && !this.frameQueue.length && this._twActive()) { this._reconcileOnFrame(now, true); this._twDirty = true; this._scheduleRaf(); } else this.onTimewarp?.(this._twState());
  }
  onPong(ts, hasScrollAck = false, now = this.now()) { if (hasScrollAck) this._twHasExplicitAck = true; if (ts > 0) { const rtt = Math.max(0.1, now - ts); this.rttEstimateMs = this.rttEstimateMs ? this.rttEstimateMs * 0.7 + rtt * 0.3 : rtt; this.onTimewarp?.(this._twState()); } }
  cancelTimewarp(repaint = true, clearRect = false) { this._clearDecayTimer(); const had = this._twActive(); if (clearRect) this._twRect = null; this._twPending.length = 0; this._twDx = this._twDy = 0; this._twDecaying = this._twAckHasActual = this._lastFrameUnacked = false; this._twAckSumX = this._twAckSumY = 0; if (had && repaint && this._hasBase) { this._twDirty = true; this._scheduleRaf(); } if (had || clearRect) this.onTimewarp?.(this._twState()); }
  _reconcileOnFrame(now, forceExplicit = false) {
    if (!this._twPending.length && !this._twDx && !this._twDy) return;
    const consumed = [], remaining = [], explicitReady = this._twPending.some((p) => p.seq <= this._twAckedSeq);
    if (explicitReady) for (const p of this._twPending) (p.seq <= this._twAckedSeq ? consumed : remaining).push(p);
    else if (!forceExplicit) {
      const gap = this._lastServerFrameAt > 0 ? now - this._lastServerFrameAt : 1e9, isDamage = gap >= 45, cut = this._twHasExplicitAck ? Math.max(600, this.rttEstimateMs * 1.6) : (this.rttEstimateMs > 0 ? (isDamage ? this.rttEstimateMs * 0.8 : Math.max(220, this.rttEstimateMs * 1.05)) : (isDamage ? 25 : 220));
      for (const p of this._twPending) (now - p.sentAt >= cut ? consumed : remaining).push(p);
      if (consumed.length && isDamage && !this._twHasExplicitAck) { const rtt = Math.max(1, now - consumed[0].sentAt); this.rttEstimateMs = this.rttEstimateMs ? this.rttEstimateMs * 0.7 + rtt * 0.3 : rtt; }
    }
    if (!consumed.length) { this._lastFrameUnacked = true; return; }
    this._lastFrameUnacked = false;
    let cAppX = 0, cAppY = 0, cRawX = 0, cRawY = 0; for (const p of consumed) { cAppX += p.dx; cAppY += p.dy; cRawX += p.rawDx; cRawY += p.rawDy; }
    let err = Math.hypot(cAppX - cRawX, cAppY - cRawY);
    if (this._twAckHasActual) { err = Math.hypot(cAppX + this._twAckSumX, cAppY + this._twAckSumY); this._twAckSumX = this._twAckSumY = 0; this._twAckHasActual = false; }
    this.reconcileErrorPx = +err.toFixed(2); this.scrollReconciles++; this._twPending = remaining;
    let rx = 0, ry = 0; for (const p of remaining) { rx += p.dx; ry += p.dy; } const [limX, limY] = this._twBounds();
    this._twDx = remaining.length ? clampVal(rx, -limX, limX) : 0; this._twDy = remaining.length ? clampVal(ry, -limY, limY) : 0; this._twDecaying = false;
    if (!remaining.length) this._clearDecayTimer(); this.onTimewarp?.(this._twState());
  }
  _paintTimewarp(now = this.now()) {
    if (!this._hasBase || !this._baseCanvas || !this.ctx) return false;
    if (this._twDecaying) {
      const dt = Math.max(1, Math.min(50, now - (this._twLastDecayAt || now))), k = Math.exp(-dt / 50); this._twLastDecayAt = now; this._twDx *= k; this._twDy *= k;
      if (Math.hypot(this._twDx, this._twDy) < 0.5) { this._twDx = this._twDy = 0; this._twDecaying = false; this._twPending.length = 0; this._twAckSumX = this._twAckSumY = 0; this._twAckHasActual = false; } else this._scheduleRaf();
    }
    this._drawEdgeClamped(this._baseCanvas, this._twDx, this._twDy); this._twDirty = false; this._twLastPaintAt = now;
    let measured = false; const tAbs = absNow();
    for (const p of this._twPending) if (!p.onsetDone) { p.onsetDone = true; this.scrollOnsetMs = +(p.tsAbs ? Math.max(0, tAbs - p.tsAbs) : Math.max(0, now - p.sentAt)).toFixed(2); measured = true; }
    if (measured || !this._twActive()) this.onTimewarp?.(this._twState()); return true;
  }
  _emitUnsupported(detail) { this.state = "unsupported"; this.lastError = detail; this.onState?.({ state: "unsupported", transport: this.transport, codec: this.codec, detail }); }
  async probeAndSendCaps() {
    if (this._destroyed) return null;
    if (!this.VideoDecoderImpl || !this.EncodedVideoChunkImpl) { this._emitUnsupported("WebCodecs VideoDecoder unavailable (requires secure HTTPS context or supported browser)"); return null; }
    const caps = this._capsCache || (this._capsCache = await probeCodecCapabilities(this.VideoDecoderImpl));
    if (this._destroyed) return caps;
    if (!caps.supported) { this._emitUnsupported(caps.detail || "No supported WebCodecs decoder"); return caps; }
    this.sendControl?.({ t: "caps", h264_444: Boolean(caps.h264_444), hevc_444: Boolean(caps.hevc_444) }); return caps;
  }
  handleHello(m) { if (!m || typeof m !== "object") return; if (typeof m.codec === "string" && m.codec) this.codec = m.codec; if (typeof m.profile === "string" && m.profile) this.profile = m.profile; if (m.chroma === "420") this.is444 = false; else if (m.chroma === "444") this.is444 = true; if (m.w > 0 && m.h > 0) { this.width = m.w; this.height = m.h; } if (m.fps > 0) this.fps = m.fps; if (m.rttMs > 0) this.rttEstimateMs = m.rttMs; this.ensureDecoder(this.codec); }
  ensureDecoder(codec = this.codec) {
    if (this.decoder && this.decoder.state !== "closed" && this.decoderCodec === codec) return true;
    if (this._configuring && this.decoderCodec === codec) return "configuring";
    if (!this.VideoDecoderImpl || !this.EncodedVideoChunkImpl) { if (this.state !== "unsupported") this._emitUnsupported("WebCodecs VideoDecoder unavailable (requires secure HTTPS context or supported browser)"); return false; }
    this._closeDecoder(); this.needKey = true;
    if (typeof this.VideoDecoderImpl.isConfigSupported !== "function") { this.decoder = new this.VideoDecoderImpl({ output: (vf) => this._onDecoded(vf), error: () => this._onDecoderError() }); this.decoder.configure({ codec, optimizeForLatency: true }); this.decoderCodec = codec; this.decoderAccel = "no-preference"; this.lastError = ""; if (this.state === "unsupported") { this.state = "connected"; this.onState?.({ state: "connected", transport: this.transport, codec: this.codec, detail: "" }); } return true; }
    this._configuring = true; this.decoderCodec = codec; const gen = ++this._configGen;
    selectDecoderConfig(codec, this.VideoDecoderImpl).then((sel) => { if (this._destroyed || gen !== this._configGen) return; this._configuring = false; if (!sel.ok) { this.decoderCodec = ""; this._preConfigQueue.length = 0; this._emitUnsupported(sel.detail); return; } try { const d = new this.VideoDecoderImpl({ output: (vf) => this._onDecoded(vf), error: () => this._onDecoderError() }); d.configure(sel.config); this.decoder = d; this.decoderCodec = codec; this.decoderAccel = sel.accel; this.lastError = ""; if (this.state === "unsupported") { this.state = "connected"; this.onState?.({ state: "connected", transport: this.transport, codec: this.codec, detail: "" }); } for (const q of this._preConfigQueue.splice(0)) this.ingestBinary(q); if (this.needKey) this.requestKeyframe(this.now(), true); } catch (e) { this.decoderCodec = ""; this._preConfigQueue.length = 0; this._emitUnsupported(String(e?.message || e)); } });
    return "configuring";
  }
  _closeDecoder() { this._configGen++; this._configuring = false; this._preConfigQueue.length = 0; this.pending.clear(); const d = this.decoder; this.decoder = null; this.decoderCodec = ""; if (d) try { if (d.state !== "closed") d.close(); } catch {} }
  _onDecoderError(now = this.now()) { this.needKey = true; this._closeDecoder(); this.requestKeyframe(now); }
  requestKeyframe(now = this.now(), force = false) { if (!force && now - this.lastKfReqAt < this.kfCooldownMs) return false; this.lastKfReqAt = now; this.sendControl?.({ t: "kf", force: true }); return true; }
  ingestBinary(buf, now = this.now()) {
    const u8 = toU8(buf); if (!u8?.byteLength) return { ok: false, reason: "invalid" };
    if (u8[0] === MAGIC_AUDIO_04) { const p = parseAudioPacket04(u8); if (!p) return { ok: false, reason: "invalid_audio" }; this.audioFrames++; this.onAudio?.(p); return { ok: true, kind: "audio", codec: p.codec, seq: p.seq, zeroCopy: p.zeroCopy, byteLength: p.byteLength }; }
    if (u8[0] === MAGIC_CURSOR_09) { const c = parseCursorPacket09(u8); if (!c) return { ok: false, reason: "invalid_cursor" }; this.onCursor?.(c); return { ok: true, kind: "cursor", hash: c.hash, w: c.w, h: c.h, hotX: c.hotX, hotY: c.hotY, zeroCopy: c.zeroCopy }; }
    if (u8[0] === MAGIC_FEC_53) { const r = this.fec.ingest(u8); return r ? { ...this.ingestBinary(r.frame, now), usedFec: r.usedFec, usedWasm: r.usedWasm } : { ok: true, pending: true, reason: "fec_pending" }; }
    const f = parseVideoFrame06(u8); if (!f || !f.payload.byteLength || !f.width || !f.height) return { ok: false, reason: "invalid" };
    this.wireSamples.push({ t: now, b: f.totalBytes }); this.crf = f.crf; this.is444 = f.is444; this.srvGrabMs = f.grabConvUs / 1000; this.srvEncMs = f.encUs / 1000;
    const decState = this.ensureDecoder(this.codec);
    if (decState === "configuring") { if (this._preConfigQueue.length >= 16) this._preConfigQueue.shift(); this._preConfigQueue.push(u8.slice()); return { ok: true, pending: true, reason: "configuring" }; }
    if (!decState) return { ok: false, reason: "no_decoder" };
    if (f.isKey) { this.needKey = false; this.lastEpoch = f.epoch; this.lastFid = f.fid; this.keyframes++; }
    else if (this.needKey) { this.requestKeyframe(now); return { ok: false, reason: "need_key" }; }
    else if (f.epoch !== this.lastEpoch || f.fid !== ((this.lastFid + 1) >>> 0)) { this.needKey = true; this.requestKeyframe(now); return { ok: false, reason: "gap" }; }
    else this.lastFid = f.fid;
    if (f.isPaintover) this.paintovers++;
    const ts = ++this.chunkSeq;
    this.pending.set(ts, { ep: f.epoch, fid: f.fid, submitAt: now, isKey: f.isKey, isPaintover: f.isPaintover, bytes: f.totalBytes, grabConvUs: f.grabConvUs, encUs: f.encUs, width: f.width, height: f.height });
    if (this.pending.size > 64) this.pending.delete(this.pending.keys().next().value);
    try { this.decoder.decode(new this.EncodedVideoChunkImpl({ type: f.isKey ? "key" : "delta", timestamp: ts, data: f.payload })); return { ok: true, isKey: f.isKey, epoch: f.epoch, fid: f.fid }; }
    catch { this._onDecoderError(now); return { ok: false, reason: "decode_error" }; }
  }
  notifyPointer(now = this.now()) { this.lastPointerAt = now; }
  getMaxQueue(now = this.now()) { return (now - this.lastPointerAt) < 200 ? 1 : 2; }
  _onDecoded(vf) {
    const now = this.now(), meta = this.pending.get(vf.timestamp);
    if (meta) { this.pending.delete(vf.timestamp); const dt = Math.max(0, now - meta.submitAt); this.decodeMs = this.decodeMs ? this.decodeMs * 0.8 + dt * 0.2 : dt; this.sendControl?.({ t: "ack", ep: meta.ep, fid: meta.fid }); }
    const qMax = this.getMaxQueue(now); while (this.frameQueue.length >= qMax) { this.frameQueue.shift().vf.close(); this.skips++; }
    this.frameQueue.push({ vf, meta: meta || null }); this._scheduleRaf();
  }
  paintLatest(now = this.now()) {
    if (!this.frameQueue.length) return (this._twDirty || this._twDecaying) ? this._paintTimewarp(now) : false;
    const qMax = this.getMaxQueue(now); while (this.frameQueue.length > qMax) { this.frameQueue.shift().vf.close(); this.skips++; }
    const { vf, meta } = this.frameQueue.shift(); if (this.frameQueue.length) this._scheduleRaf();
    const w = vf.displayWidth || vf.codedWidth || meta?.width || this.width, h = vf.displayHeight || vf.codedHeight || meta?.height || this.height; let drawMs = 0;
    try {
      if (this.canvas && w > 0 && h > 0 && (this.canvas.width !== w || this.canvas.height !== h)) { this.canvas.width = w; this.canvas.height = h; }
      if (w > 0 && h > 0) { this.width = w; this.height = h; }
      const t0 = this.now(); this._syncBase(vf, this.width, this.height); if (this._twActive()) this._reconcileOnFrame(now);
      if ((this._twDx || this._twDy) && this._baseCanvas) this._drawEdgeClamped(this._baseCanvas, this._twDx, this._twDy); else if (this.ctx) this.ctx.drawImage(vf, 0, 0);
      drawMs = Math.max(0, this.now() - t0);
    } finally { vf.close(); }
    this._lastServerFrameAt = now; if (!this._twActive()) this._twDirty = false;
    if (this.lastPaintAt > 0) { const g = now - this.lastPaintAt; if (g > 0 && g < 5000) this.paintSamples.push({ t: now, g }); }
    this.lastPaintAt = now; this.framesPainted++;
    this.onFramePainted?.({ width: this.width, height: this.height, decodeMs: this.decodeMs, drawMs, qDepth: this.getQueueDepth(), bytes: meta?.bytes || 0, isKey: Boolean(meta?.isKey), isPaintover: Boolean(meta?.isPaintover), grabConvUs: meta?.grabConvUs || 0, encUs: meta?.encUs || 0, skips: this.skips, timewarpActive: this._twActive(), reconcileErrorPx: this.reconcileErrorPx });
    return true;
  }
  snapshotRegion(x, y, w, h) {
    if (!this.ctx || !this.canvas?.width || !this.canvas?.height) return null;
    const sx = clampVal(Math.floor(x || 0), 0, this.canvas.width - 1), sy = clampVal(Math.floor(y || 0), 0, this.canvas.height - 1), sw = clampVal(Math.floor(w || 1), 1, this.canvas.width - sx), sh = clampVal(Math.floor(h || 1), 1, this.canvas.height - sy);
    return { x: sx, y: sy, w: sw, h: sh, frameWidth: this.canvas.width, frameHeight: this.canvas.height, buffer: this.ctx.getImageData(sx, sy, sw, sh).data.buffer };
  }
  flushQueue() { if (this.rafId && this.caf) { this.caf(this.rafId); this.rafId = 0; } while (this.frameQueue.length) this.frameQueue.shift().vf.close(); }
  getQueueDepth() { return this.frameQueue.length + (this.decoder?.decodeQueueSize || 0); }
  getStats(now = this.now()) {
    const pCut = now - 3000, wCut = now - 2000;
    while (this.paintSamples.length && this.paintSamples[0].t < pCut) this.paintSamples.shift();
    while (this.wireSamples.length && this.wireSamples[0].t < wCut) this.wireSamples.shift();
    let visFps = 0, p95GapMs = 0, freezesGt100 = 0, wireBytes = 0;
    if (this.paintSamples.length) { const gaps = this.paintSamples.map((s) => s.g).sort((a, b) => a - b); p95GapMs = gaps[Math.min(gaps.length - 1, Math.floor(gaps.length * 0.95))]; freezesGt100 = gaps.filter((g) => g > 100).length; visFps = this.paintSamples.length / Math.min(3, Math.max(0.25, (now - Math.max(pCut, this.paintSamples[0].t - this.paintSamples[0].g)) / 1000)); }
    for (const s of this.wireSamples) wireBytes += s.b;
    const wSpan = this.wireSamples.length ? Math.min(2, Math.max(0.5, (now - Math.max(wCut, this.wireSamples[0].t)) / 1000)) : 1;
    return { visFps: +visFps.toFixed(1), p95GapMs: +p95GapMs.toFixed(1), freezesGt100, decodeMs: +this.decodeMs.toFixed(2), skips: this.skips, qDepth: this.getQueueDepth(), wireMbps: +((wireBytes * 8) / (wSpan * 1e6)).toFixed(2), crf: +this.crf.toFixed(2), srvGrabMs: +this.srvGrabMs.toFixed(2), srvEncMs: +this.srvEncMs.toFixed(2), framesPainted: this.framesPainted, keyframes: this.keyframes, paintovers: this.paintovers, fecRecovered: this.fec.recovered, fecWasmLoaded: Boolean(this.fec.fecWasm), audioFrames: this.audioFrames, transport: this.transport, width: this.width, height: this.height, codec: this.codec, decoderAccel: this.decoderAccel, is444: this.is444, state: this.state, lastError: this.lastError, ...this._twState() };
  }
  resetSession() { this.flushQueue(); this.cancelTimewarp(false, true); this._twSentTs.clear(); this._hasBase = false; this._lastServerFrameAt = 0; this._twAckedSeq = 0; this._twHasExplicitAck = false; this._twBlockedDir = 0; this._twBlockedUntil = 0; this.fec.reset(); this.needKey = true; this.lastEpoch = this.lastFid = -1; this._closeDecoder(); }
  destroy() { this._destroyed = true; this.resetSession(); this._baseCtx = this._baseCanvas = null; this.ctx = this.canvas = null; }
}
const urlHost = (u) => { try { return u ? new URL(u).hostname : ""; } catch { return ""; } }, isLoopback = (h) => /^(?:(?:.+\.)?localhost|127(?:\.\d{1,3}){3}|\[?::1\]?)$/i.test(h || ""), fmtPubAddr = (a) => { const s = typeof a === "string" ? a.trim() : ""; if (!s || /^(?:0\.0\.0\.0|\[::\]|::)(?::|$)/.test(s)) return ""; if (s.startsWith("[")) return s; const c = s.lastIndexOf(":"); return c > s.indexOf(":") ? (/^\d+$/.test(s.slice(c + 1)) ? `[${s.slice(0, c)}]:${s.slice(c + 1)}` : `[${s}]`) : s; };
export class PulseTransportLadder {
  constructor(opts = {}) { Object.assign(this, { wsUrl: opts.wsUrl || "", wtCertHashUrl: opts.wtCertHashUrl || "", wtUrl: opts.wtUrl || "", wtCertHash: opts.wtCertHash || null, fetchTimeoutMs: opts.fetchTimeoutMs ?? WT_FETCH_TIMEOUT_MS, wtTimeoutMs: opts.wtTimeoutMs ?? WT_READY_TIMEOUT_MS, wtBidiFallbackMs: opts.wtBidiFallbackMs ?? 1500, watchdogMs: opts.watchdogMs ?? DEFAULT_WATCHDOG_MS, pingIntervalMs: opts.pingIntervalMs ?? DEFAULT_PING_MS, backoffBaseMs: opts.backoffBaseMs ?? 400, backoffMaxMs: opts.backoffMaxMs ?? 5000, now: opts.now || defaultNow, fetchImpl: opts.fetchImpl !== undefined ? opts.fetchImpl : globalThis.fetch, WebTransportImpl: opts.WebTransportImpl !== undefined ? opts.WebTransportImpl : globalThis.WebTransport, WebSocketImpl: opts.WebSocketImpl !== undefined ? opts.WebSocketImpl : globalThis.WebSocket, onBinary: opts.onBinary || null, onControl: opts.onControl || null, onState: opts.onState || null, transport: "ws", natType: opts.natType || "", publicAddr: opts.publicAddr || "", punchEndpoint: opts.punchEndpoint || "", _gen: 0, _want: false, _connected: false, _ws: null, _wt: null, _wtCtrlW: null, _wtDgramW: null, _wtPend: [], _wtBidiAttached: false, _wtServerBidi: false, _wtBidiTimer: 0, _timer: 0, _pingTimer: 0, _lastRxAt: 0, _lastPingAt: 0, _pingsSent: 0, _pendingMove: null, _moveFlushTimer: 0, _backoff: opts.backoffBaseMs ?? 400 }); }
  connect(urls = {}) { if (urls.wsUrl !== undefined) this.wsUrl = urls.wsUrl; if (urls.wtCertHashUrl !== undefined) this.wtCertHashUrl = urls.wtCertHashUrl; this._backoff = this.backoffBaseMs; this._want = true; this._start(); }
  _start() { this._closeSockets(); const gen = ++this._gen; if (typeof this.WebTransportImpl === "function" && (this.wtCertHashUrl || (this.wtUrl && this.wtCertHash))) this._tryWebTransport(gen); else this._connectWs(gen); }
  disconnect() { this._want = false; this._gen++; this._closeSockets(); this.onState?.({ state: "disconnected", transport: this.transport }); }
  destroy() { this._want = false; this._gen++; this._closeSockets(); }
  _touchRx() { this._lastRxAt = this.now(); }
  _stopWatchdog() { if (this._pingTimer) { clearInterval(this._pingTimer); this._pingTimer = 0; } this._connected = false; }
  _startWatchdog(gen) { this._stopWatchdog(); this._connected = true; const t = this.now(); this._lastRxAt = t; this._pingsSent = 0; this._lastPingAt = t; const sendPing = () => { if (!this._connected || gen !== this._gen) return; this.sendControl({ t: "ping", ts: this.now() }); this._pingsSent++; this._lastPingAt = this.now(); }; sendPing(); const pingEvery = this.watchdogMs > 0 ? Math.min(this.pingIntervalMs, Math.max(15, Math.floor(this.watchdogMs / 3))) : this.pingIntervalMs, tickEvery = this.watchdogMs > 0 ? Math.max(10, Math.min(pingEvery, Math.floor(this.watchdogMs / 3))) : pingEvery; if (tickEvery > 0) this._pingTimer = setInterval(() => { if (!this._connected || gen !== this._gen || this.checkWatchdog(gen)) return; if (this.now() - this._lastPingAt >= pingEvery) sendPing(); }, tickEvery); }
  checkWatchdog(gen = this._gen) { if (!this._connected || gen !== this._gen || !(this.watchdogMs > 0) || this._pingsSent <= 0) return false; if (this.now() - this._lastRxAt > this.watchdogMs) { this._scheduleReconnect(gen, "watchdog_timeout"); return true; } return false; }
  _scheduleReconnect(gen, reason = "") { if (gen !== this._gen) return; this._closeSockets(); if (!this._want) { this.onState?.({ state: "disconnected", transport: this.transport }); return; } this.onState?.({ state: "reconnecting", transport: this.transport, ...(reason ? { reason } : {}) }); const d = this._backoff; this._backoff = Math.min(this.backoffMaxMs, d * 2); this._timer = setTimeout(() => { this._timer = 0; if (this._want && gen === this._gen) this._start(); }, d); }
  _closeSockets() { this._stopWatchdog(); if (this._timer) { clearTimeout(this._timer); this._timer = 0; } if (this._wtBidiTimer) { clearTimeout(this._wtBidiTimer); this._wtBidiTimer = 0; } if (this._moveFlushTimer) { clearTimeout(this._moveFlushTimer); this._moveFlushTimer = 0; } this._pendingMove = null; this._wtBidiAttached = this._wtServerBidi = false; if (this._ws) { const s = this._ws; this._ws = null; s.onopen = s.onmessage = s.onclose = s.onerror = null; try { s.close(); } catch {} } if (this._wt) { const w = this._wt; this._wt = null; this._wtCtrlW = this._wtDgramW = null; this._wtPend.length = 0; try { w.close(); } catch {} } }
  async _tryWebTransport(gen) {
    this.transport = "webtransport"; this.onState?.({ state: "connecting", transport: "webtransport" });
    let wtUrl = this.wtUrl, hashBytes = parseCertHash(this.wtCertHash), wt = null; const cands = [], baseHost = urlHost(this.wsUrl) || globalThis.location?.hostname || "";
    if (!wtUrl || !hashBytes) {
      const ac = typeof AbortController === "function" ? new AbortController() : null; let ft = 0; this.natType = this.publicAddr = this.punchEndpoint = "";
      try { const fetchFn = this.fetchImpl; if (typeof fetchFn !== "function") throw 0;
        const j = await new Promise((res, rej) => { ft = setTimeout(() => { ac?.abort(); rej(0); }, this.fetchTimeoutMs); Promise.resolve(fetchFn(this.wtCertHashUrl, { cache: "no-store", credentials: "same-origin", ...(ac ? { signal: ac.signal } : {}) })).then((r) => (r?.ok ? r.json() : Promise.reject(0))).then((d) => { clearTimeout(ft); res(d); }, (e) => { clearTimeout(ft); rej(e); }); });
        const raw = typeof j?.url === "string" ? j.url.trim() : "", fh = baseHost.includes(":") && !baseHost.startsWith("[") ? `[${baseHost}]` : baseHost;
        this.natType = typeof j?.natType === "string" ? j.natType.trim() : ""; this.publicAddr = typeof j?.publicAddr === "string" ? j.publicAddr.trim() : ""; this.punchEndpoint = typeof j?.punchEndpoint === "string" ? j.punchEndpoint.trim() : ""; hashBytes = parseCertHash(j?.hash);
        wtUrl = (raw && !/^https:\/\/(?:0\.0\.0\.0|\[::\])(?::|\/|$)/.test(raw) ? raw : "") || wtUrl || (j?.port > 0 && fh ? `https://${fh}:${j.port}/wt` : "");
        if (this.natType === "symmetric" && !((!baseHost || isLoopback(baseHost)) && isLoopback(urlHost(wtUrl)))) throw 0;
        const tok = (wtUrl.match(/[?&]token=([^&]+)/) || raw.match(/[?&]token=([^&]+)/) || (this.wtCertHashUrl || "").match(/[?&]token=([^&]+)/) || (this.wsUrl || "").match(/[?&]token=([^&]+)/))?.[1] || "";
        const addCand = (u) => { if (!u) return; const full = tok && !/[?&]token=/.test(u) ? `${u}${u.includes("?") ? "&" : "?"}token=${tok}` : u; try { const norm = new URL(full).href; if (!cands.some((c) => c.norm === norm)) cands.push({ url: full, norm }); } catch {} };
        addCand(wtUrl); if (this.publicAddr && this.natType !== "symmetric") { const pa = fmtPubAddr(this.publicAddr); if (pa) addCand(`https://${pa}/wt`); } if (!cands.length || !hashBytes) throw 0;
      } catch { clearTimeout(ft); if (gen === this._gen && this._want) this._connectWs(gen); return; }
    } else cands.push({ url: wtUrl, norm: wtUrl });
    for (const { url } of cands) {
      if (gen !== this._gen || !this._want) return; let cur = null, rt = 0;
      try { cur = new this.WebTransportImpl(url, { serverCertificateHashes: [{ algorithm: "sha-256", value: hashBytes.buffer.slice(hashBytes.byteOffset, hashBytes.byteOffset + 32) }] }); cur.closed?.catch?.(() => {}); this._wt = cur; await new Promise((res, rej) => { rt = setTimeout(() => rej(new Error("wt_timeout")), this.wtTimeoutMs); Promise.resolve(cur.ready).then(() => { clearTimeout(rt); res(); }, (e) => { clearTimeout(rt); rej(e); }); }); wt = cur; break; }
      catch { clearTimeout(rt); if (cur) try { cur.close(); } catch {} if (this._wt === cur) this._wt = null; }
    }
    if (!wt || gen !== this._gen || !this._want) { if (wt) try { wt.close(); } catch {} else if (gen === this._gen && this._want) this._connectWs(gen); return; }
    this._backoff = this.backoffBaseMs; this.transport = "webtransport"; this._startWatchdog(gen); this.onState?.({ state: "connected", transport: "webtransport" });
    try { this._wtDgramW = wt.datagrams?.writable?.getWriter?.() || null; } catch {}
    if (wt.incomingBidirectionalStreams?.getReader) this._pump(gen, wt.incomingBidirectionalStreams.getReader(), (b) => this._attachBidi(gen, b, true));
    if (typeof wt.createBidirectionalStream === "function") this._wtBidiTimer = setTimeout(() => { this._wtBidiTimer = 0; if (gen === this._gen && this._wt === wt && !this._wtBidiAttached) wt.createBidirectionalStream().then((b) => { if (gen === this._gen && this._wt === wt && !this._wtBidiAttached) this._attachBidi(gen, b, false); }).catch(() => {}); }, this.wtBidiFallbackMs);
    if (wt.datagrams?.readable?.getReader) this._pump(gen, wt.datagrams.readable.getReader(), (d) => { this._touchRx(); this.onBinary?.(d); });
    if (wt.incomingUnidirectionalStreams?.getReader) this._pump(gen, wt.incomingUnidirectionalStreams.getReader(), (s) => s?.getReader && this._readUni(gen, s.getReader()));
    wt.closed?.then(() => this._onWtClosed(gen), () => this._onWtClosed(gen));
  }
  async _pump(gen, r, onVal) { try { while (gen === this._gen) { const { value, done } = await r.read(); if (done || gen !== this._gen) break; if (value) onVal(value); } } catch {} finally { try { r.releaseLock(); } catch {} } }
  _attachBidi(gen, bidi, isServer = false) { if (this._wtBidiTimer) { clearTimeout(this._wtBidiTimer); this._wtBidiTimer = 0; } if (!isServer) { if (this._wtBidiAttached) return; this._wtBidiAttached = true; } else { const firstSrv = !this._wtServerBidi; this._wtServerBidi = this._wtBidiAttached = true; if (!firstSrv) { if (bidi?.readable?.getReader) this._pumpCtrl(gen, bidi.readable.getReader()); return; } } if (bidi?.writable?.getWriter) { this._wtCtrlW = bidi.writable.getWriter(); for (const b of this._wtPend.splice(0)) this._wtCtrlW.write(b).catch(() => {}); } if (bidi?.readable?.getReader) this._pumpCtrl(gen, bidi.readable.getReader()); }
  async _readUni(gen, r) { const chunks = []; let len = 0; try { while (gen === this._gen) { const { value, done } = await r.read(); if (done) break; const u = toU8(value); if (u?.byteLength) { chunks.push(u); len += u.byteLength; } } } catch { return; } finally { try { r.releaseLock(); } catch {} } if (gen !== this._gen || !len) return; this._touchRx(); const out = chunks.length === 1 ? chunks[0] : new Uint8Array(len); if (chunks.length > 1) for (let i = 0, o = 0; i < chunks.length; o += chunks[i++].byteLength) out.set(chunks[i], o); if (out[0] === 0x7b) { for (const l of textDec.decode(out).split("\n")) if (l.trim()) try { this.onControl?.(JSON.parse(l)); } catch {} } else this.onBinary?.(out); }
  async _pumpCtrl(gen, r) { let buf = ""; try { while (gen === this._gen) { const { value, done } = await r.read(); if (done || gen !== this._gen) break; const u = toU8(value); if (!u?.byteLength) continue; this._touchRx(); if (!buf && (u[0] === MAGIC_VIDEO_06 || u[0] === MAGIC_AUDIO_04 || u[0] === MAGIC_CURSOR_09 || u[0] === MAGIC_FEC_53)) { this.onBinary?.(u); continue; } buf += textDec.decode(u, { stream: true }); for (let nl; (nl = buf.indexOf("\n")) >= 0;) { const l = buf.slice(0, nl).trim(); buf = buf.slice(nl + 1); if (l) try { this.onControl?.(JSON.parse(l)); } catch {} } if (buf.startsWith("{") && buf.endsWith("}")) { try { this.onControl?.(JSON.parse(buf)); buf = ""; } catch {} } } } catch {} finally { try { r.releaseLock(); } catch {} } }
  _onWtClosed(gen) { if (gen === this._gen && this._wt) { this._stopWatchdog(); if (this._wtBidiTimer) { clearTimeout(this._wtBidiTimer); this._wtBidiTimer = 0; } this._wt = this._wtCtrlW = this._wtDgramW = null; this._wtBidiAttached = this._wtServerBidi = false; this._wtPend.length = 0; if (this._want && this.wsUrl) this._connectWs(gen); } }
  _connectWs(gen) {
    if (gen !== this._gen || !this._want || !this.wsUrl || typeof this.WebSocketImpl !== "function") return;
    this._closeSockets(); this.transport = "ws"; this.onState?.({ state: "connecting", transport: "ws" });
    const sock = new this.WebSocketImpl(this.wsUrl); this._ws = sock; sock.binaryType = "arraybuffer";
    sock.onopen = () => { if (this._ws === sock && gen === this._gen) { this._backoff = this.backoffBaseMs; this._startWatchdog(gen); this.onState?.({ state: "connected", transport: "ws" }); } };
    sock.onmessage = (ev) => { if (this._ws !== sock || gen !== this._gen) return; this._touchRx(); if (typeof ev.data === "string") { try { this.onControl?.(JSON.parse(ev.data)); } catch {} return; } if (ev.data instanceof ArrayBuffer || ArrayBuffer.isView(ev.data)) this.onBinary?.(ev.data); else ev.data?.arrayBuffer?.().then((ab) => { if (this._ws === sock && gen === this._gen) this.onBinary?.(ab); }).catch(() => {}); };
    sock.onclose = () => { if (this._ws !== sock || gen !== this._gen) return; this._ws = null; this._scheduleReconnect(gen); };
  }
  _flushPendingMove() { this._moveFlushTimer = 0; if (!this._pendingMove || !this._ws || this._ws.readyState !== (this.WebSocketImpl?.OPEN ?? 1)) { this._pendingMove = null; return; } if (this._ws.bufferedAmount > 4096) { this._moveFlushTimer = setTimeout(() => this._flushPendingMove(), 16); return; } const mv = this._pendingMove; this._pendingMove = null; this._ws.send(JSON.stringify(mv)); }
  sendControl(obj) {
    if (!obj) return false;
    if (this.transport === "webtransport" && this._wt) { const b = textEnc.encode(JSON.stringify(obj) + "\n"); if (obj.t === "m" && this._wtDgramW) { this._wtDgramW.write(b).catch(() => {}); return true; } if (this._wtCtrlW) { this._wtCtrlW.write(b).catch(() => {}); return true; } return this._wtPend.length < 32 ? (this._wtPend.push(b), true) : false; }
    if (this._ws?.readyState === (this.WebSocketImpl?.OPEN ?? 1)) { if (obj.t === "m") { if (this._ws.bufferedAmount > 4096) { this._pendingMove = obj; if (!this._moveFlushTimer) this._moveFlushTimer = setTimeout(() => this._flushPendingMove(), 16); return false; } this._pendingMove = null; } this._ws.send(JSON.stringify(obj)); return true; }
    return false;
  }
}
if (typeof self !== "undefined" && typeof self.postMessage === "function" && typeof document === "undefined") {
  let pipeline = null, ladder = null, destroyed = false, statsTimer = 0;
  const postState = (extra = {}) => self.postMessage({ type: "state", state: pipeline?.state || "idle", transport: pipeline?.transport || "ws", codec: pipeline?.codec || DEFAULT_CODEC, detail: pipeline?.lastError || "", natType: ladder?.natType || "", publicAddr: ladder?.publicAddr || "", ...extra });
  self.onmessage = ({ data: msg }) => {
    if (!msg || destroyed) return;
    if (msg.type === "init") {
      ladder = new PulseTransportLadder({ wsUrl: msg.wsUrl || "", wtCertHashUrl: msg.wtCertHashUrl || "", wtUrl: msg.wtUrl || "", wtCertHash: msg.wtCertHash || null, watchdogMs: msg.watchdogMs ?? DEFAULT_WATCHDOG_MS, onBinary: (b) => pipeline?.ingestBinary(b), onControl: (m) => { if (!m || typeof m !== "object") return; if (m.t === "hello") { pipeline?.handleHello(m); postState(); } else if (m.t === "scrollAck" || m.t === "scroll_ack") pipeline?.onScrollAck(m.scrollSeq ?? m.scroll_seq ?? m.seq, m.actualDx ?? m.dx, m.actualDy ?? m.dy, defaultNow(), m.rect, m.moved); else if (m.t === "pong") pipeline?.onPong(m.ts, Boolean(m.scrollAck)); else if (m.t === "cur" || m.t === "cursor") self.postMessage({ type: "cursor", msg: m }); else if (m.t === "clip" || m.t === "clipboard") self.postMessage({ type: "clip", text: typeof m.text === "string" ? m.text : "", msg: m }); else self.postMessage({ type: "message", msg: m }); }, onState: ({ state, transport, reason }) => { if (!pipeline) return; if (state === "reconnecting" || state === "disconnected" || (state === "connecting" && pipeline.state === "connected")) pipeline.resetSession(); pipeline.setTransport(transport); pipeline.setState(state); postState(reason ? { reason } : {}); if (state === "connected") pipeline.probeAndSendCaps(); } });
      pipeline = new PulseVideoPipeline({ canvas: msg.canvas, scrollTimewarp: Boolean(msg.scrollTimewarp), requireVerifiedRect: msg.requireVerifiedRect !== false, rttEstimateMs: msg.rttEstimateMs || 0, sendControl: (o) => ladder?.sendControl(o), onState: (st) => postState(st), onFramePainted: (info) => self.postMessage({ type: "framePainted", info }), onTimewarp: (tw) => self.postMessage({ type: "timewarp", tw }), onCursor: (c) => self.postMessage({ type: "cursor09", hotX: c.hotX, hotY: c.hotY, w: c.w, h: c.h, hash: c.hash, byteOffset: c.byteOffset, byteLength: c.byteLength, buffer: c.buffer }, c.transfer), onAudio: (a) => self.postMessage({ type: "audio", codec: a.codec, channels: a.channels, frameMs: a.frameMs, sampleRate: a.sampleRate, seq: a.seq, serverPtsUs: a.serverPtsUs, byteOffset: a.byteOffset, byteLength: a.byteLength, buffer: a.buffer }, a.transfer) });
      if (msg.fecWasmUrl) loadOptionalFecWasm(msg.fecWasmUrl).then((w) => { if (w && !destroyed) pipeline?.setFecWasm(w); });
      statsTimer = setInterval(() => { if (pipeline && !destroyed) self.postMessage({ type: "stats", stats: { ...pipeline.getStats(), natType: ladder?.natType || "", publicAddr: ladder?.publicAddr || "" } }); }, 250);
    } else if (msg.type === "connect") ladder?.connect({ wsUrl: msg.wsUrl, wtCertHashUrl: msg.wtCertHashUrl });
    else if (msg.type === "disconnect") { ladder?.disconnect(); pipeline?.resetSession(); pipeline?.setState("disconnected"); postState(); }
    else if (msg.type === "pause") { pipeline?.cancelTimewarp(true, true); pipeline?.flushQueue(); ladder?.sendControl({ t: "pause" }); }
    else if (msg.type === "resume") { pipeline?.flushQueue(); ladder?.sendControl({ t: "resume" }); pipeline?.requestKeyframe(defaultNow(), true); }
    else if (msg.type === "kf") pipeline?.requestKeyframe(defaultNow(), true);
    else if (msg.type === "setTimewarp") pipeline?.setScrollTimewarp(msg.enabled);
    else if (msg.type === "cancelTimewarp") pipeline?.cancelTimewarp(true, true);
    else if (msg.type === "input" && msg.event) { if (msg.event.t === "wp" && msg.scrollSeq > 0) pipeline?.recordScroll(msg.scrollSeq, msg.event.dx, msg.event.dy, msg.tsAbs || 0, defaultNow(), msg.event.x ?? -1, msg.event.y ?? -1); else if ((msg.event.t === "b" && msg.event.d) || (msg.event.t === "k" && msg.event.d) || msg.event.t === "release") pipeline?.cancelTimewarp(true, true); if (msg.event.t === "m" || msg.event.t === "b") pipeline?.notifyPointer(); ladder?.sendControl(msg.scrollSeq > 0 ? { ...msg.event, scrollSeq: msg.scrollSeq } : msg.event); }
    else if (msg.type === "resize" && msg.w > 0 && msg.h > 0) { pipeline?.cancelTimewarp(true, true); ladder?.sendControl({ t: "resize", w: Math.round(msg.w), h: Math.round(msg.h) }); }
    else if (msg.type === "clip") ladder?.sendControl({ t: "clip", text: typeof msg.text === "string" ? msg.text : "" });
    else if (msg.type === "snapshotRegion") { const reg = pipeline?.snapshotRegion(msg.x, msg.y, msg.w, msg.h); if (!reg) self.postMessage({ type: "snapshotRegionResult", id: msg.id, error: "not_ready" }); else self.postMessage({ type: "snapshotRegionResult", id: msg.id, ...reg }, [reg.buffer]); }
    else if (msg.type === "destroy") { destroyed = true; if (statsTimer) clearInterval(statsTimer); statsTimer = 0; ladder?.destroy(); ladder = null; pipeline?.destroy(); pipeline = null; }
  };
}
