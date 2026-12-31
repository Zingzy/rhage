// Pulse Canonical AudioWorkletProcessor — Adaptive 20-60 ms Dejitter Ring + Linear Sample-Rate Resampling (48 kHz <-> 44.1 kHz)

class PulseAudioProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this._sr = typeof sampleRate === "number" && sampleRate > 0 ? sampleRate : 48000;
    this._channels = 2;
    this._cap = Math.max(4096, Math.ceil(this._sr * 0.25));
    this._ring = [new Float32Array(this._cap), new Float32Array(this._cap)];
    this._readIdx = 0;
    this._writeIdx = 0;
    this._buffered = 0;

    this._minTargetMs = 20;
    this._maxTargetMs = 60;
    this._targetMs = 24;
    this._priming = true;
    this._playing = false;

    this._fadeLen = 64;
    this._fadeInPos = 0;
    this._fadeOutPos = 0;
    this._lastSample = [0, 0];

    this._rsInit = false;
    this._rsPhase = 1;
    this._rsPrev = [0, 0];
    this._rsInRate = 0;

    this._underruns = 0;
    this._trimDrops = 0;
    this._samplesPlayed = 0;
    this._packetSamples = Math.max(128, Math.round(this._sr * 0.02));
    this._cleanQuanta = 0;
    this._statsQuanta = 0;
    this._reportedStart = false;

    this.port.onmessage = (ev) => this._onMsg(ev.data);
  }

  _ensureChannels(ch) {
    const n = Math.max(1, Math.min(8, ch | 0));
    while (this._ring.length < n) {
      this._ring.push(new Float32Array(this._cap));
      this._lastSample.push(0);
      this._rsPrev.push(0);
    }
    this._channels = n;
  }

  _targetFrames() {
    return Math.round((this._sr * this._targetMs) / 1000);
  }

  _trimExcess() {
    const target = this._targetFrames();
    const maxFrames = Math.min(this._cap - 256, target + Math.round((this._sr * 40) / 1000));
    if (this._buffered <= maxFrames) return;
    const drop = this._buffered - target;
    this._readIdx = (this._readIdx + drop) % this._cap;
    this._buffered -= drop;
    this._trimDrops++;
    this._fadeInPos = this._fadeLen;
  }

  _commitWritten(frames) {
    if (frames <= 0) return;
    const cap = this._cap;
    this._packetSamples = frames;
    if (this._buffered + frames > cap) {
      const overflow = this._buffered + frames - cap;
      this._readIdx = (this._readIdx + overflow) % cap;
      this._buffered = cap;
    } else {
      this._buffered += frames;
    }
    this._trimExcess();
  }

  _pushResampled(ch, frames, inRate, readSample) {
    const cap = this._cap;
    let w = this._writeIdx;

    if (!inRate || inRate === this._sr) {
      this._rsInit = false;
      this._rsInRate = this._sr;
      for (let i = 0; i < frames; i++) {
        for (let c = 0; c < ch; c++) {
          this._ring[c][w] = readSample(c, i);
        }
        if (++w >= cap) w = 0;
      }
      this._writeIdx = w;
      this._commitWritten(frames);
      return;
    }

    const step = inRate / this._sr;
    if (!this._rsInit || this._rsInRate !== inRate) {
      for (let c = 0; c < ch; c++) this._rsPrev[c] = readSample(c, 0);
      this._rsPhase = 1;
      this._rsInit = true;
      this._rsInRate = inRate;
    }

    let p = this._rsPhase;
    let outFrames = 0;
    while (p < frames) {
      const idx = Math.floor(p);
      const frac = p - idx;
      for (let c = 0; c < ch; c++) {
        const s0 = idx === 0 ? this._rsPrev[c] : readSample(c, idx - 1);
        const s1 = readSample(c, idx);
        this._ring[c][w] = s0 + (s1 - s0) * frac;
      }
      if (++w >= cap) w = 0;
      outFrames++;
      p += step;
    }
    this._rsPhase = p - frames;
    for (let c = 0; c < ch; c++) this._rsPrev[c] = readSample(c, frames - 1);
    this._writeIdx = w;
    this._commitWritten(outFrames);
  }

  _pushPCM16(msg) {
    if (!msg.buffer || !(msg.byteLength > 0)) return;
    const ch = Math.max(1, Math.min(8, msg.channels | 0 || 2));
    const frames = Math.floor(msg.byteLength / (2 * ch));
    if (frames <= 0) return;
    this._ensureChannels(ch);
    const inRate = typeof msg.sampleRate === "number" && msg.sampleRate > 0 ? msg.sampleRate : 48000;
    const off = msg.byteOffset || 0;
    const len = frames * ch;
    const src = (off & 1) === 0
      ? new Int16Array(msg.buffer, off, len)
      : new Int16Array(msg.buffer.slice(off, off + len * 2));
    this._pushResampled(ch, frames, inRate, (c, i) => src[i * ch + c] / 32768);
  }

  _pushF32(msg) {
    const chList = msg.channels;
    if (!Array.isArray(chList) || !chList.length) return;
    const frames = chList[0]?.length || 0;
    if (frames <= 0) return;
    const ch = chList.length;
    this._ensureChannels(ch);
    const inRate = typeof msg.sampleRate === "number" && msg.sampleRate > 0 ? msg.sampleRate : 48000;
    this._pushResampled(ch, frames, inRate, (c, i) => chList[c][i]);
  }

  _onMsg(msg) {
    if (!msg) return;
    if (msg.type === "pcm16") {
      this._pushPCM16(msg);
    } else if (msg.type === "f32") {
      this._pushF32(msg);
    } else if (msg.type === "reset") {
      this._readIdx = 0;
      this._writeIdx = 0;
      this._buffered = 0;
      this._priming = true;
      this._rsInit = false;
      this._rsPhase = 1;
      for (let c = 0; c < this._rsPrev.length; c++) this._rsPrev[c] = 0;
      if (this._playing) this._fadeOutPos = this._fadeLen;
      this._playing = false;
      this._postStats();
    }
  }

  _postStats() {
    const framesPlayed = this._samplesPlayed > 0
      ? Math.max(1, Math.round(this._samplesPlayed / this._packetSamples))
      : 0;
    this.port.postMessage({
      type: "stats",
      audioBufferMs: +((this._buffered * 1000) / this._sr).toFixed(1),
      audioUnderruns: this._underruns,
      audioFramesPlayed: framesPlayed,
      audioTargetMs: this._targetMs,
      audioTrimDrops: this._trimDrops,
    });
  }

  process(_inputs, outputs) {
    const output = outputs[0];
    if (!output || !output.length) return true;
    const outCh = output.length;
    const blockLen = output[0].length;
    const targetFrames = this._targetFrames();

    if (this._priming) {
      if (this._buffered >= targetFrames) {
        this._priming = false;
        this._playing = true;
        this._fadeInPos = this._fadeLen;
        this._fadeOutPos = 0;
      } else {
        for (let i = 0; i < blockLen; i++) {
          const g = this._fadeOutPos > 0 ? (--this._fadeOutPos) / this._fadeLen : 0;
          for (let c = 0; c < outCh; c++) {
            const s = g > 0 ? (this._lastSample[c] || 0) * g : 0;
            output[c][i] = s;
            if (g === 0) this._lastSample[c] = 0;
          }
        }
        if (++this._statsQuanta >= 75) {
          this._statsQuanta = 0;
          this._postStats();
        }
        return true;
      }
    }

    const cap = this._cap;
    let r = this._readIdx;
    let underran = false;

    for (let i = 0; i < blockLen; i++) {
      if (this._buffered > 0) {
        const gain = this._fadeInPos > 0
          ? (this._fadeLen - (--this._fadeInPos)) / this._fadeLen
          : 1;
        for (let c = 0; c < outCh; c++) {
          const srcCh = c < this._channels ? c : 0;
          const s = this._ring[srcCh][r] * gain;
          output[c][i] = s;
          this._lastSample[c] = s;
        }
        r++;
        if (r >= cap) r = 0;
        this._buffered--;
        this._samplesPlayed++;
      } else {
        if (!underran) {
          underran = true;
          this._underruns++;
          this._targetMs = Math.min(this._maxTargetMs, this._targetMs + 10);
          this._priming = true;
          this._playing = false;
          this._cleanQuanta = 0;
          this._fadeOutPos = this._fadeLen;
        }
        const g = this._fadeOutPos > 0 ? (--this._fadeOutPos) / this._fadeLen : 0;
        for (let c = 0; c < outCh; c++) {
          const s = g > 0 ? (this._lastSample[c] || 0) * g : 0;
          output[c][i] = s;
          if (g === 0) this._lastSample[c] = 0;
        }
      }
    }
    this._readIdx = r;

    if (!underran) {
      if (++this._cleanQuanta >= 560 && this._targetMs > this._minTargetMs) {
        this._cleanQuanta = 0;
        this._targetMs = Math.max(this._minTargetMs, this._targetMs - 4);
      }
      if (!this._reportedStart && this._samplesPlayed > 0) {
        this._reportedStart = true;
        this._postStats();
      }
    }

    if (++this._statsQuanta >= 75) {
      this._statsQuanta = 0;
      this._postStats();
    }
    return true;
  }
}

registerProcessor("pulse-audio-processor", PulseAudioProcessor);
