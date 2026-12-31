export declare const MAGIC_VIDEO_06: 0x06;
export declare const HEADER_SIZE_06: 32;
export declare const DEFAULT_CODEC: "avc1.F40028";
export declare const KF_COOLDOWN_MS: 600;
export declare const FLAG_IS_KEY: 0x01;
export declare const FLAG_IS_PAINTOVER: 0x02;
export declare const FLAG_IS_444: 0x04;

export declare const MAGIC_AUDIO_04: 0x04;
export declare const HEADER_SIZE_04: 20;
export declare const AUDIO_CODEC_PCM16: 1;
export declare const AUDIO_CODEC_OPUS: 2;

export declare const MAGIC_CURSOR_09: 0x09;
export declare const HEADER_SIZE_09: 13;
export declare const CURSOR_MAX_DIM: 256;
export declare const DEFAULT_MAX_TIMEWARP_PX: 200;

export declare const MAGIC_FEC_53: 0x53;
export declare const HEADER_SIZE_53: 20;
export declare const FEC_FLAG_KEY: 0x01;
export declare const FEC_FLAG_PARITY: 0x02;
export declare const FEC_FLAG_UDP: 0x04;
export declare const FEC_FLAG_MULTI: 0x08;

export declare const WT_FETCH_TIMEOUT_MS: 700;
export declare const WT_READY_TIMEOUT_MS: 1200;
export declare const DEFAULT_WATCHDOG_MS: 6000;
export declare const DEFAULT_PING_MS: 2000;

export type BinaryInput = Uint8Array | ArrayBuffer | ArrayBufferView;
export type TransportKind = "ws" | "webtransport";
export type ChromaSubsampling = "444" | "420";
export type ConnectionState =
  | "idle"
  | "connecting"
  | "connected"
  | "reconnecting"
  | "disconnected"
  | "unsupported"
  | "error";

export interface VideoFrame06 {
  magic: typeof MAGIC_VIDEO_06;
  flags: number;
  isKey: boolean;
  isPaintover: boolean;
  is444: boolean;
  width: number;
  height: number;
  epoch: number;
  fid: number;
  serverPtsUs: bigint;
  grabConvUs: number;
  encUs: number;
  crfQ4: number;
  crf: number;
  totalBytes: number;
  payload: Uint8Array;
}

export interface AudioPacket04 {
  magic: typeof MAGIC_AUDIO_04;
  codec: typeof AUDIO_CODEC_PCM16 | typeof AUDIO_CODEC_OPUS;
  channels: number;
  frameMs: number;
  sampleRate: number;
  seq: number;
  serverPtsUs: bigint;
  byteOffset: number;
  byteLength: number;
  buffer: ArrayBufferLike;
  transfer: ArrayBufferLike[];
  zeroCopy: boolean;
}

export interface CursorPacket09 {
  magic: typeof MAGIC_CURSOR_09;
  hotX: number;
  hotY: number;
  w: number;
  h: number;
  hash: number;
  byteOffset: number;
  byteLength: number;
  buffer: ArrayBufferLike | null;
  transfer: ArrayBufferLike[];
  zeroCopy: boolean;
}

export interface FecShard53 {
  magic: typeof MAGIC_FEC_53;
  flags: number;
  isKey: boolean;
  isParity: boolean;
  k: number;
  m: number;
  shardIdx: number;
  blockIdx: number;
  blockCount: number;
  shardLen: number;
  epoch: number;
  frameId: number;
  origLen: number;
  payload: Uint8Array;
}

export interface FecEncodeResult {
  parity: Uint8Array;
  shardLen: number;
}

export interface FecReassembleResult {
  frame: Uint8Array;
  usedFec: boolean;
  usedWasm: boolean;
  epoch: number;
  frameId: number;
}

export interface FecWasmExports {
  memory?: WebAssembly.Memory;
  recover?: (
    shards: Uint8Array,
    presentMask: number,
    shardLen: number,
    k: number,
    m: number,
  ) => BinaryInput | null;
  cauchy_recover?: (
    inPtr: number,
    inLen: number,
    mask: number,
    shardLen: number,
    k: number,
    m: number,
    outPtr: number,
    outLen: number,
  ) => number | bigint;
  pulse_cauchy_recover?: FecWasmExports["cauchy_recover"];
  pulse_cauchy_encode_parity?: (
    inPtr: number,
    inLen: number,
    k: number,
    m: number,
    outPtr: number,
    outLen: number,
  ) => number | bigint;
  blood_alloc?: (size: number, align?: number) => number;
  blood_free?: (ptr: number, size?: number) => void;
  alloc?: (size: number, align?: number) => number;
  malloc?: (size: number, align?: number) => number;
  free?: (ptr: number, size?: number) => void;
  __wasm_call_ctors?: () => void;
}

export type CodecSelectionResult =
  | {
      ok: true;
      config: VideoDecoderConfig;
      codec: string;
      accel: HardwareAcceleration;
    }
  | {
      ok: false;
      detail: string;
    };

export interface CodecCapabilities {
  supported: boolean;
  h264_444: boolean;
  hevc_444: boolean;
  h264_420: boolean;
  detail?: string;
}

export interface BarcodeDecodeResult {
  frameIdx: number;
  wallMsU32: number;
  subMs: number;
}

export interface E2ELatencyStats {
  latest: number;
  avg: number;
  p50: number;
  p95: number;
  p99: number;
  min: number;
  max: number;
  count: number;
  barcodeValid: number;
  barcodeInvalid: number;
  lastFrameIdx: number;
}

export interface AudioStats {
  audioBufferMs: number;
  audioUnderruns: number;
  audioFramesPlayed: number;
  audioUsingWorklet: boolean;
  audioMuted: boolean;
  audioPlaying: boolean;
}

export interface LocalEchoStats {
  localEcho: boolean;
  localEchoActive: boolean;
  keyEchoOnsetMs: number;
  keyEchoCount: number;
  keyEchoReconciles: number;
}

export interface TimewarpStats {
  scrollOnsetMs: number;
  reconcileErrorPx: number;
  timewarpActive: boolean;
  timewarpDx: number;
  timewarpDy: number;
  scrollSeq: number;
  scrollReconciles: number;
  scrollTimewarp: boolean;
  rttEstimateMs: number;
  scrollRect?: [number, number, number, number] | null;
}

export interface PulseClientStats extends AudioStats, LocalEchoStats, TimewarpStats {
  visFps: number;
  p95GapMs: number;
  freezesGt100: number;
  decodeMs: number;
  skips: number;
  qDepth: number;
  wireMbps: number;
  crf: number;
  srvGrabMs: number;
  srvEncMs: number;
  framesPainted: number;
  keyframes: number;
  paintovers: number;
  fecRecovered: number;
  fecWasmLoaded: boolean;
  audioFrames: number;
  transport: TransportKind;
  natType: string;
  publicAddr: string;
  wtNatType: string;
  wtPublicAddr: string;
  width: number;
  height: number;
  codec: string;
  decoderAccel: string;
  is444: boolean;
  chroma: ChromaSubsampling;
  state: ConnectionState;
  lastError: string;
  cursorUpdates: number;
  cursorCacheHits: number;
  clipboardUpdates: number;
  lastClipboardText: string;
  e2eMs: E2ELatencyStats;
}

export type RhageClientStats = PulseClientStats;

export interface PulseStateEvent {
  type?: "state";
  state: ConnectionState;
  transport: TransportKind;
  codec?: string;
  detail?: string;
  reason?: string;
  natType?: string;
  publicAddr?: string;
}

export type RhageStateEvent = PulseStateEvent;

export interface PulseFramePaintedInfo {
  width: number;
  height: number;
  decodeMs: number;
  drawMs: number;
  qDepth: number;
  bytes: number;
  isKey: boolean;
  isPaintover: boolean;
  grabConvUs: number;
  encUs: number;
  skips: number;
  timewarpActive: boolean;
  reconcileErrorPx: number;
}

export interface PulseCursorEvent {
  t: "cursor09" | "cur" | "cursor";
  w?: number;
  h?: number;
  cssW?: number;
  cssH?: number;
  hx?: number;
  hy?: number;
  x?: number;
  y?: number;
  scale?: number;
  hash?: number;
  dataUrl?: string;
  png?: string;
  cached?: boolean;
}

export type PulseInputEvent =
  | { t: "m"; x: number; y: number }
  | { t: "b"; b: 1 | 2 | 3; d: boolean; x: number; y: number }
  | { t: "wp"; x: number; y: number; dx: number; dy: number; scrollSeq?: number }
  | { t: "k"; ks: number; d: boolean }
  | { t: "paste"; text: string }
  | { t: "release" }
  | { t: "clip"; text: string }
  | { t: "resize"; w: number; h: number };

export interface PulseControlMessage {
  t: string;
  [key: string]: unknown;
}

export interface PulseAudioOptions {
  workletUrl?: string;
  useWorklet?: boolean;
  muted?: boolean;
  targetJitterSec?: number;
  maxLatencySec?: number;
  ringCap?: number;
  onStats?: (stats: AudioStats) => void;
  AudioContextImpl?: typeof AudioContext | null;
  AudioDecoderImpl?: typeof AudioDecoder | null;
  EncodedAudioChunkImpl?: typeof EncodedAudioChunk | null;
  AudioWorkletNodeImpl?: typeof AudioWorkletNode | null;
}

export interface LocalKeyEchoOptions {
  canvas?: HTMLCanvasElement | null;
  enabled?: boolean;
  timeoutMs?: number;
  onChange?: (stats: LocalEchoStats) => void;
}

export interface PulseVideoClientOptions {
  canvas: HTMLCanvasElement;
  wsUrl?: string;
  wtCertHashUrl?: string;
  fecWasmUrl?: string;
  clipboardUrl?: string;
  workerUrl?: string;
  token?: string;
  allowCrossOriginToken?: boolean;
  muted?: boolean;
  audio?: boolean;
  audioOptions?: PulseAudioOptions;
  useWorker?: boolean;
  watchdogMs?: number;
  autoResize?: boolean;
  resizeDebounceMs?: number;
  scrollTimewarp?: boolean;
  requireVerifiedRect?: boolean;
  localEcho?: boolean;
  localEchoTimeoutMs?: number;
  rttEstimateMs?: number;
  pauseWhenHidden?: boolean;
  disconnectWhenHidden?: boolean;
  clipboardPasteShortcut?: boolean;
  exposeGlobalStats?: boolean;
  barcodeDetect?: boolean;
  isMac?: boolean;
  onStats?: (stats: PulseClientStats) => void;
  onState?: (event: PulseStateEvent) => void;
  onCursor?: (cursor: PulseCursorEvent) => void;
  onFramePainted?: (info: PulseFramePaintedInfo) => void;
  onInput?: (event: PulseInputEvent) => void;
  onClipboard?: (text: string, msg?: PulseControlMessage) => void;
  onAudio?: (pkt: AudioPacket04) => void;
  WorkerImpl?: typeof Worker;
  WebSocketImpl?: typeof WebSocket;
  WebTransportImpl?: typeof globalThis.WebTransport;
  VideoDecoderImpl?: typeof VideoDecoder | null;
  EncodedVideoChunkImpl?: typeof EncodedVideoChunk | null;
  ResizeObserverImpl?: typeof ResizeObserver;
  fetchImpl?: typeof fetch;
  requestAnimationFrameImpl?: typeof requestAnimationFrame | null;
  cancelAnimationFrameImpl?: typeof cancelAnimationFrame | null;
  windowImpl?: Window | null;
  documentImpl?: Document | null;
  now?: () => number;
}

export type RhageClientOptions = PulseVideoClientOptions;

export interface PulseVideoPipelineOptions {
  canvas?: HTMLCanvasElement | OffscreenCanvas | null;
  sendControl?: (msg: PulseControlMessage) => void;
  onFramePainted?: (info: PulseFramePaintedInfo) => void;
  onAudio?: (pkt: AudioPacket04) => void;
  onCursor?: (pkt: CursorPacket09) => void;
  onTimewarp?: (tw: TimewarpStats) => void;
  onState?: (event: PulseStateEvent) => void;
  VideoDecoderImpl?: typeof VideoDecoder | null;
  EncodedVideoChunkImpl?: typeof EncodedVideoChunk | null;
  requestAnimationFrameImpl?: typeof requestAnimationFrame | null;
  cancelAnimationFrameImpl?: typeof cancelAnimationFrame | null;
  now?: () => number;
  kfCooldownMs?: number;
  codec?: string;
  transport?: TransportKind;
  scrollTimewarp?: boolean;
  requireVerifiedRect?: boolean;
  maxTimewarpPx?: number;
  rttEstimateMs?: number;
  fecWasm?: FecWasmExports | null;
}

export interface PulseTransportLadderOptions {
  wsUrl?: string;
  wtCertHashUrl?: string;
  wtUrl?: string;
  wtCertHash?: BinaryInput | string | null;
  fetchTimeoutMs?: number;
  wtTimeoutMs?: number;
  wtBidiFallbackMs?: number;
  watchdogMs?: number;
  pingIntervalMs?: number;
  backoffBaseMs?: number;
  backoffMaxMs?: number;
  natType?: string;
  publicAddr?: string;
  punchEndpoint?: string;
  now?: () => number;
  fetchImpl?: typeof fetch;
  WebTransportImpl?: typeof globalThis.WebTransport;
  WebSocketImpl?: typeof WebSocket;
  onBinary?: (buf: ArrayBuffer | Uint8Array) => void;
  onControl?: (msg: PulseControlMessage) => void;
  onState?: (state: { state: ConnectionState; transport: TransportKind; reason?: string }) => void;
}

export interface CapturedRegion {
  x: number;
  y: number;
  w: number;
  h: number;
  frameWidth: number;
  frameHeight: number;
  imageData: ImageData;
}

export declare function appendToken(
  rawUrl: string,
  token?: string,
  opts?: boolean | { allowCrossOrigin?: boolean },
): string;
export declare function mapKeysym(key: string): number | null;
export declare function normPt(
  el: { width?: number; height?: number; getBoundingClientRect(): DOMRect },
  clientX: number,
  clientY: number,
  fw?: number,
  fh?: number,
): { x: number; y: number } | null;
export declare function decodeBarcodeRGBA(rgba: Uint8ClampedArray | Uint8Array): BarcodeDecodeResult | null;

export declare function cauchyCoeff(r: number, c: number): number;
export declare function cauchyEncodeParity(input: BinaryInput, k: number, m: number): FecEncodeResult;
export declare function cauchyRecover(
  shardsIn: BinaryInput,
  presentMask: number,
  shardLen: number,
  k: number,
  m: number,
): Uint8Array;
export declare function parseFecShard53(buf: BinaryInput): FecShard53 | null;
export declare function loadOptionalFecWasm(
  url: string,
  fetchImpl?: typeof fetch,
): Promise<FecWasmExports | null>;
export declare function parseCertHash(input: BinaryInput | string | null | undefined): Uint8Array | null;
export declare function parseAudioPacket04(
  buf: BinaryInput,
  opts?: { zeroCopy?: boolean },
): AudioPacket04 | null;
export declare function parseCursorPacket09(
  buf: BinaryInput,
  opts?: { zeroCopy?: boolean },
): CursorPacket09 | null;
export declare function parseVideoFrame06(buf: BinaryInput): VideoFrame06 | null;
export declare function selectDecoderConfig(
  requestedCodec: string,
  VideoDecoderImpl?: typeof VideoDecoder | null,
): Promise<CodecSelectionResult>;
export declare function probeCodecCapabilities(
  VideoDecoderImpl?: typeof VideoDecoder | null,
): Promise<CodecCapabilities>;

export declare class LocalKeyEcho {
  constructor(opts?: LocalKeyEchoOptions);
  setAnchor(clientX: number, clientY: number): void;
  onKeyDown(e: KeyboardEvent): boolean;
  onServerFrame(): void;
  onPointerMove(): void;
  clear(reconciled?: boolean): void;
  setEnabled(enabled: boolean): void;
  isEnabled(): boolean;
  isActive(): boolean;
  getStats(): LocalEchoStats;
  destroy(): void;
}

export declare class AudioPlayer {
  constructor(opts?: PulseAudioOptions);
  getStats(): AudioStats;
  unlock(): boolean;
  reset(): void;
  setMuted(muted: boolean): void;
  isMuted(): boolean;
  enqueue(pkt: AudioPacket04): boolean;
  destroy(): void;
}

export declare class CauchyFecReassembler {
  maxInflight: number;
  fecWasm: FecWasmExports | null;
  recovered: number;
  wasmRecoveries: number;
  completed: number;
  shardsReceived: number;
  constructor(opts?: { maxInflight?: number; fecWasm?: FecWasmExports | null });
  setFecWasm(w: FecWasmExports | null): void;
  reset(): void;
  ingest(buf: BinaryInput): FecReassembleResult | null;
}

export declare class PulseVideoPipeline {
  constructor(opts?: PulseVideoPipelineOptions);
  setState(state: ConnectionState, detail?: string): void;
  setTransport(transport: TransportKind): void;
  setFecWasm(w: FecWasmExports | null): void;
  setScrollTimewarp(enabled: boolean): void;
  recordScroll(
    seq: number,
    dx: number,
    dy: number,
    tsAbs?: number,
    now?: number,
    px?: number,
    py?: number,
  ): boolean;
  onScrollAck(
    seq: number,
    actualDx?: number,
    actualDy?: number,
    now?: number,
    rect?: number[] | null,
    moved?: boolean,
  ): void;
  onPong(ts: number, hasScrollAck?: boolean, now?: number): void;
  cancelTimewarp(repaint?: boolean, clearRect?: boolean): void;
  probeAndSendCaps(): Promise<CodecCapabilities | null>;
  handleHello(msg: PulseControlMessage): void;
  ensureDecoder(codec?: string): boolean | "configuring";
  requestKeyframe(now?: number, force?: boolean): boolean;
  ingestBinary(buf: BinaryInput, now?: number): Record<string, unknown>;
  notifyPointer(now?: number): void;
  getMaxQueue(now?: number): number;
  paintLatest(now?: number): boolean;
  snapshotRegion(x: number, y: number, w: number, h: number): (Omit<CapturedRegion, "imageData"> & { buffer: ArrayBufferLike }) | null;
  flushQueue(): void;
  getQueueDepth(): number;
  getStats(now?: number): Omit<PulseClientStats, keyof AudioStats | keyof LocalEchoStats | "natType" | "publicAddr" | "wtNatType" | "wtPublicAddr" | "chroma" | "cursorUpdates" | "cursorCacheHits" | "clipboardUpdates" | "lastClipboardText" | "e2eMs">;
  resetSession(): void;
  destroy(): void;
}

export declare class PulseTransportLadder {
  transport: TransportKind;
  natType: string;
  publicAddr: string;
  watchdogMs: number;
  constructor(opts?: PulseTransportLadderOptions);
  connect(urls?: { wsUrl?: string; wtCertHashUrl?: string }): void;
  disconnect(): void;
  destroy(): void;
  checkWatchdog(gen?: number): boolean;
  sendControl(msg: PulseControlMessage): boolean;
}

export declare class PulseVideoClient {
  canvas: HTMLCanvasElement;
  token: string;
  wsUrl: string;
  wtCertHashUrl: string;
  fecWasmUrl: string;
  clipboardUrl: string;
  workerUrl: string;
  usingWorker: boolean;
  frameWidth: number;
  frameHeight: number;
  scrollTimewarp: boolean;
  localEcho: boolean;
  autoResize: boolean;
  audio: AudioPlayer | null;
  constructor(opts: PulseVideoClientOptions);
  connect(): void;
  disconnect(): void;
  updateConnection(opts?: { wsUrl?: string; wtCertHashUrl?: string; token?: string }): void;
  setAutoResize(enabled: boolean): void;
  requestKeyframe(): void;
  setScrollTimewarp(enabled: boolean): void;
  isScrollTimewarpEnabled(): boolean;
  cancelScrollTimewarp(): void;
  setLocalEcho(enabled: boolean): void;
  isLocalEchoEnabled(): boolean;
  sendInput(ev: PulseInputEvent, meta?: { scrollSeq?: number; tsAbs?: number } | null): void;
  sendResize(w: number, h: number): void;
  sendClipboard(text: string): void;
  setMuted(muted: boolean): void;
  isMuted(): boolean;
  getStats(): PulseClientStats;
  captureRegion(x: number, y: number, w: number, h: number): Promise<CapturedRegion>;
  destroy(): void;
}

export declare const RhageClient: typeof PulseVideoClient;
export type RhageClient = PulseVideoClient;

export interface PulseViewerEventMap {
  "pulse-state": CustomEvent<PulseStateEvent>;
  "pulse-error": CustomEvent<PulseStateEvent>;
  "pulse-stats": CustomEvent<PulseClientStats>;
  "rhage-state": CustomEvent<PulseStateEvent>;
  "rhage-error": CustomEvent<PulseStateEvent>;
  "rhage-stats": CustomEvent<PulseClientStats>;
}

export declare class PulseViewerElement extends HTMLElement {
  static readonly observedAttributes: readonly string[];
  connect(): void;
  disconnect(): void;
  updateConnection(opts?: { wsUrl?: string; wtCertHashUrl?: string; token?: string }): void;
  setAutoResize(enabled: boolean): void;
  requestKeyframe(): void;
  setMuted(muted: boolean): void;
  isMuted(): boolean;
  setScrollTimewarp(enabled: boolean): void;
  setLocalEcho(enabled: boolean): void;
  sendClipboard(text: string): void;
  sendResize(w: number, h: number): void;
  getStats(): PulseClientStats | null;
  captureRegion(x: number, y: number, w: number, h: number): Promise<CapturedRegion>;
  addEventListener<K extends keyof PulseViewerEventMap>(
    type: K,
    listener: (this: PulseViewerElement, ev: PulseViewerEventMap[K]) => unknown,
    options?: boolean | AddEventListenerOptions,
  ): void;
  addEventListener(
    type: string,
    listener: EventListenerOrEventListenerObject,
    options?: boolean | AddEventListenerOptions,
  ): void;
}

export declare class RhageViewerElement extends PulseViewerElement {}

export declare function registerPulseViewer(registry?: CustomElementRegistry): boolean;
export declare function registerRhageViewer(registry?: CustomElementRegistry): boolean;

declare global {
  interface HTMLElementTagNameMap {
    "rhage-viewer": RhageViewerElement;
    "pulse-viewer": PulseViewerElement;
  }
}

export default PulseVideoClient;
