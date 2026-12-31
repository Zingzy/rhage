// Pulse Drop-in <pulse-viewer> Custom Element (Zero-Dependency ESM Web Component)
import { PulseVideoClient } from "./pulse-video-client.js";

const BaseElement = typeof HTMLElement !== "undefined" ? HTMLElement : class {};

function parseBoolAttr(el, name, defaultVal) {
  if (!el.hasAttribute(name)) return defaultVal;
  const v = (el.getAttribute(name) || "").trim().toLowerCase();
  if (v === "false" || v === "0" || v === "off" || v === "no") return false;
  return true;
}

export class PulseViewerElement extends BaseElement {
  static get observedAttributes() {
    return [
      "ws-url", "wt-cert-hash-url", "fec-wasm-url", "worker-url", "worklet-url",
      "token", "muted", "auto-resize", "scroll-timewarp", "local-echo",
      "pause-when-hidden", "disconnect-when-hidden", "auto-connect",
    ];
  }

  constructor() {
    super();
    this._client = null;
    this._canvas = null;
    this._banner = null;
    this._bannerText = null;
    if (typeof this.attachShadow === "function") {
      const root = this.attachShadow({ mode: "open" });
      root.innerHTML = [
        "<style>",
        ":host{display:block;position:relative;width:100%;height:100%;background:#05070a;overflow:hidden;font-family:-apple-system,BlinkMacSystemFont,Inter,system-ui,sans-serif;}",
        "canvas{width:100%;height:100%;display:block;object-fit:contain;outline:none;touch-action:none;background:#000;}",
        ".banner{position:absolute;inset:0;display:none;align-items:center;justify-content:center;padding:20px;background:rgba(5,7,10,0.82);backdrop-filter:blur(8px);color:#e8eef7;text-align:center;}",
        ".banner.show{display:flex;}",
        ".card{max-width:420px;padding:14px 18px;border-radius:12px;background:rgba(15,20,30,0.95);border:1px solid rgba(251,113,133,0.35);font-size:13px;line-height:1.45;}",
        "</style>",
        '<canvas width="1280" height="720" tabindex="0" aria-label="Pulse Remote Desktop"></canvas>',
        '<div class="banner" role="alert"><div class="card"></div></div>',
      ].join("");
      this._canvas = root.querySelector("canvas");
      this._banner = root.querySelector(".banner");
      this._bannerText = root.querySelector(".card");
    }
  }

  _emit(name, detail) {
    if (typeof this.dispatchEvent !== "function") return;
    const Ev = typeof CustomEvent === "function" ? CustomEvent : null;
    if (Ev) this.dispatchEvent(new Ev(name, { detail, bubbles: true, composed: true }));
  }

  _createClient(extraOpts = {}) {
    if (this._client) return this._client;
    if (!this._canvas) throw new Error("pulse-viewer canvas unavailable");
    const wsUrl = this.getAttribute("ws-url") || "";
    const wtCertHashUrl = this.getAttribute("wt-cert-hash-url") || "";
    const fecWasmUrl = this.getAttribute("fec-wasm-url") || "";
    const workerUrl = this.getAttribute("worker-url") || "/pulse-video-worker.js";
    const workletUrl = this.getAttribute("worklet-url") || "/pulse-audio-worklet.js";
    const token = this.hasAttribute("token") ? (this.getAttribute("token") || "") : undefined;
    const muted = parseBoolAttr(this, "muted", true);
    const autoResize = parseBoolAttr(this, "auto-resize", false);
    const scrollTimewarp = parseBoolAttr(this, "scroll-timewarp", false);
    const localEcho = parseBoolAttr(this, "local-echo", false);
    const pauseWhenHidden = parseBoolAttr(this, "pause-when-hidden", true);
    const disconnectWhenHidden = parseBoolAttr(this, "disconnect-when-hidden", false);

    this._client = new PulseVideoClient({
      canvas: this._canvas,
      wsUrl,
      wtCertHashUrl,
      fecWasmUrl,
      workerUrl,
      token,
      muted,
      autoResize,
      scrollTimewarp,
      localEcho,
      pauseWhenHidden,
      disconnectWhenHidden,
      exposeGlobalStats: false,
      audioOptions: { workletUrl, muted },
      onState: (st) => {
        if (this._banner && this._bannerText) {
          if (st.state === "unsupported" || st.state === "error") {
            this._bannerText.textContent = st.detail || (st.state === "unsupported" ? "Browser unsupported (WebCodecs required)" : "Connection error");
            this._banner.classList.add("show");
          } else if (st.state === "connected") {
            this._banner.classList.remove("show");
          }
        }
        this._emit("pulse-state", st);
        this._emit("rhage-state", st);
        if (st.state === "unsupported" || st.state === "error") {
          this._emit("pulse-error", st);
          this._emit("rhage-error", st);
        }
      },
      onStats: (stats) => {
        this._emit("pulse-stats", stats);
        this._emit("rhage-stats", stats);
      },
      ...extraOpts,
    });
    return this._client;
  }

  connectedCallback() {
    if (!this._canvas) return;
    this._createClient();
    if (parseBoolAttr(this, "auto-connect", true) && (this.getAttribute("ws-url") || this.getAttribute("wt-cert-hash-url"))) {
      this._client.connect();
    }
  }

  disconnectedCallback() {
    if (this._client) {
      this._client.destroy();
      this._client = null;
    }
  }

  attributeChangedCallback(name, oldVal, newVal) {
    if (oldVal === newVal || !this._client) return;
    if (name === "muted") this._client.setMuted(parseBoolAttr(this, "muted", true));
    else if (name === "scroll-timewarp") this._client.setScrollTimewarp(parseBoolAttr(this, "scroll-timewarp", false));
    else if (name === "local-echo") this._client.setLocalEcho(parseBoolAttr(this, "local-echo", false));
    else if (name === "auto-resize") this._client.setAutoResize(parseBoolAttr(this, "auto-resize", false));
    else if (name === "auto-connect") {
      const st = this._client.getStats()?.state;
      if (parseBoolAttr(this, "auto-connect", true) && (st === "idle" || st === "disconnected") && (this.getAttribute("ws-url") || this.getAttribute("wt-cert-hash-url"))) {
        this._client.connect();
      }
    } else if (name === "ws-url" || name === "wt-cert-hash-url" || name === "token") {
      const wsUrl = this.getAttribute("ws-url") || "";
      const wtCertHashUrl = this.getAttribute("wt-cert-hash-url") || "";
      const token = this.hasAttribute("token") ? (this.getAttribute("token") || "") : (name === "token" ? "" : undefined);
      const prevState = this._client.getStats()?.state;
      const wasActive = prevState === "connected" || prevState === "connecting" || prevState === "reconnecting";
      this._client.updateConnection({ wsUrl, wtCertHashUrl, token });
      if (!wsUrl && !wtCertHashUrl) {
        if (wasActive) this._client.disconnect();
      } else if (wasActive || parseBoolAttr(this, "auto-connect", true)) {
        this._client.disconnect();
        this._client.connect();
      }
    }
  }

  connect() { this._createClient().connect(); }
  disconnect() { this._client?.disconnect(); }
  requestKeyframe() { this._client?.requestKeyframe(); }
  setMuted(muted) { this._client?.setMuted(Boolean(muted)); }
  isMuted() { return this._client ? this._client.isMuted() : true; }
  setScrollTimewarp(enabled) { this._client?.setScrollTimewarp(Boolean(enabled)); }
  setLocalEcho(enabled) { this._client?.setLocalEcho(Boolean(enabled)); }
  sendClipboard(text) { this._client?.sendClipboard(text); }
  sendResize(w, h) { this._client?.sendResize(w, h); }
  getStats() { return this._client ? this._client.getStats() : null; }
  captureRegion(x, y, w, h) { return this._client ? this._client.captureRegion(x, y, w, h) : Promise.reject(new Error("not_connected")); }
}

export class RhageViewerElement extends PulseViewerElement {}

export function registerPulseViewer(registry = globalThis.customElements) {
  if (registry && typeof registry.define === "function" && !registry.get?.("pulse-viewer")) {
    registry.define("pulse-viewer", PulseViewerElement);
    return true;
  }
  return false;
}

export function registerRhageViewer(registry = globalThis.customElements) {
  if (registry && typeof registry.define === "function" && !registry.get?.("rhage-viewer")) {
    registry.define("rhage-viewer", RhageViewerElement);
    return true;
  }
  return false;
}

registerPulseViewer();
registerRhageViewer();
export default RhageViewerElement;
