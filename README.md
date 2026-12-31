# rhage

Single-binary **4:4:4** remote desktop server and zero-dependency WebCodecs browser SDK, written in **Blood (`v0.0.28`)** with thin OS capture and encoder shims.

No Electron or native viewer required. No OpenSSL, `quiche`, or `ngtcp2`. No WASM pixel decoders in the browser.

- **True 4:4:4 chroma by default**: sharp 1px colored syntax text, diffs, and UI borders instead of `4:2:0` chroma smear
- **2.34 MB single binary** (`9.78 MB` idle RSS, `17.49 ms` cold start, zero third-party runtime dylibs on macOS; `glibc <= 2.35` on Linux)
- **Pure-Blood HTTP/3 WebTransport** (`vtls` TLS 1.3 + QUIC v1 + HTTP/3 + 13-day ECDSA P-256 leaf cert + STUN/ICE + batched `sendmmsg`/`sendmsg_x`), with automatic RFC 6455 WebSocket fallback
- **Zero-RTT burst loss recovery**: Cauchy `GF(2^8)` MDS erasure coding over `<= 1150 B` UDP datagrams (native Blood server + **zero-import 13.4 KiB Blood WASM** client accelerator)
- **Drop-in browser SDK**: `<rhage-viewer>` Web Component + typed `@zingzy/rhage-client` over hardware WebCodecs (`VideoDecoder` -> `OffscreenCanvas`)
- **17.98 ms** median glass-to-glass latency over WebTransport at 58 fps (`0` freezes, `0` stalls under 20% burst=4 UDP loss)

![Real Linux VM 4:2:0 vs 4:4:4 chroma comparison](docs/assets/chroma-420-vs-444.png)

---

## By the Numbers

| Dimension | `rhage` (`v0.1.0`) | Multiplier / Advantage |
| --- | ---: | --- |
| **Chroma fidelity** | Full `4:4:4` (100% U/V) | **`4x` more chroma pixels** than `4:2:0` (`1280x720` vs `640x360` chroma planes) |
| **Download size** | **`1.25 MB`** macOS / **`1.35 MB`** Linux tarball | **`6.7x` smaller** than Sunshine (`9.0 MB`), **`19.5x-60x` smaller** than RustDesk (`26.3-82.0 MB`), **`11x+` smaller** than Selkies `pixelflux` alone (`14.8 MB`) |
| **Binary footprint** | **`2.34 MB`** macOS / **`2.7 MB`** Linux unpacked | **`3.5x` smaller** than our prior Go server (`8.27 MB`); zero third-party runtime dylibs |
| **Cold start** | **`17.49 ms`** p50 to `/health` | **`50x-170x` faster** than Python/GStreamer (~1-3 s) or Guacamole Tomcat JVM (~3-10 s) |
| **Idle memory** | **`9.78 MB`** RSS (`36.72 MB` @ 1080p60 HEVC 4:4:4) | **`38.5%` less idle RAM** than Go (`15.89 MB`), **`6x-50x` less** than Sunshine/RustDesk/Selkies/Guacamole stacks |
| **Encode speed** | **`1.15 ms`** (`libx264` 4:4:4) / **`3.08 ms`** (VT HEVC 4:4:4) | **`5.4x-14x` faster** than a 16.67 ms 60 fps frame budget; **`-83.3%`** recovery spike with intra-refresh |
| **GPU color conversion** | **`0.47 ms`** (`474 us`, Metal `444f` 720p) | **`35x` faster** than a 60 fps frame budget |
| **Glass-to-glass latency** | **`17.98 ms`** median @ `58.0 fps` (Chrome 159 WT) | **~1.1 frames** end-to-end; `0` freezes >100 ms |
| **20% bursty loss (`burst=4`)** | **`0` QUIC stalls**, `0` stream fallbacks | **`0` retransmit RTT stalls** (on a `269 ms` US-to-India link, TCP/WS stalls `270-540 ms` per drop; Cauchy FEC recovers in `<1 ms`) |
| **Browser WASM** | **`13.4 KiB`** (`0` imports, FEC only) | **`50x-200x` smaller** than shipping an FFmpeg/OpenH264 WASM pixel decoder |

### Release Package Size & Frame-Time Budget

```mermaid
xychart-beta
  title "Linux x86_64 Release Download Size (MB, lower is better)"
  x-axis ["rhage v0.1.0", "KasmVNC 1.5.2", "Sunshine", "Selkies pixelflux", "RustDesk 1.5.5"]
  y-axis "Compressed Package Size (MB)" 0 --> 28
  bar [1.35, 2.38, 9.0, 14.82, 26.34]
```

```mermaid
xychart-beta
  title "Per-Frame Processing Time vs 60 fps Budget (ms, lower is better)"
  x-axis ["Metal 444f CSC", "Linux x264 4:4:4", "Apple VT HEVC 4:4:4", "60 fps Frame Budget"]
  y-axis "Milliseconds" 0 --> 18
  bar [0.47, 1.15, 3.08, 16.67]
```

> Upstream Linux package sizes come directly from GitHub Releases (`kasmtech/KasmVNC` v1.5.2 `.deb`, `LizardByte/Sunshine` v2026.914 `.pkg.tar.zst`, `selkies-project/selkies` v2.3.2 `pixelflux` wheel excluding Python/GStreamer, `rustdesk/rustdesk` v1.5.5 `.pkg.tar.zst`). Live Linux streaming on an 8 GB Hetzner VM in Ashburn, VA (`1440x900 @ 60 fps` H.264 4:4:4 software `libx264` streaming Chrome to India over `269 ms` direct WebTransport UDP) measured `107 MB` RSS and `30%` of 1 vCPU with zero GPU.

---

## How `rhage` Compares

| Feature | **rhage** | **noVNC** | **Apache Guacamole** | **KasmVNC** | **Selkies-GStreamer** | **Sunshine + Moonlight** | **RustDesk** | **Parsec** |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **Default Chroma** | **4:4:4** | RGB / Tight (high BW) | PNG / WebP / JPEG | WebP / JPEG | 4:2:0 (4:4:4 opt-in) | 4:2:0 (HEVC 4:4:4 opt-in) | 4:2:0 (4:4:4 opt-in) | 4:2:0 (4:4:4 paid) |
| **Linux Package Size** | **1.35 MB** (2.7 MB bin) | Xvnc + Python stack | Tomcat JVM + guacd | 2.38 MB (+ Perl/Xorg) | 14.8 MB wheel + Python + GStreamer | 9.0 MB (+ Moonlight client) | 26.3-82.0 MB | Proprietary |
| **Idle Server RAM** | **9.78 MB** (macOS) | ~50-120 MB | ~250-500 MB (JVM) | ~60-150 MB | ~150-300 MB | ~60-120 MB | ~80-150 MB | ~80-150 MB |
| **Cold Start** | **17.49 ms** | ~300-800 ms | ~3-10 s (Tomcat) | ~500 ms-1 s | ~1-3 s (GStreamer) | ~200-500 ms | ~300-800 ms | ~500 ms+ |
| **Browser Client** | Native WebCodecs (`<rhage-viewer>`) | JS Canvas | JS Canvas | JS / WASM | WebRTC `<video>` | Native app required | Native app (web beta) | Native app required |
| **Transport & Loss Recovery** | **HTTP/3 WebTransport datagrams + Cauchy FEC** (WS fallback) | TCP / WebSocket (HoL stalls) | TCP / WebSocket (HoL stalls) | TCP / WebSocket (HoL stalls) | WebRTC (ICE/SDP/SRTP) | UDP RTP + FEC | TCP / UDP relay | Proprietary BUD (UDP) |
| **Embeddable Web SDK** | **Yes** (`<rhage-viewer>`, 13.4 KiB WASM, 0 deps) | RFB class | Custom client API | Iframe / viewer | WebRTC frontend | No | No | Enterprise SDK |
| **macOS Apple Silicon HW 4:4:4** | VideoToolbox HEVC 4:4:4 + Metal `444f` | Screen Sharing (VNC) | VNC bridge | Linux only | Linux only | Software / 4:2:0 | Yes | macOS host (4:2:0) |
| **Linux Capture / Encode** | X11 SHM / PipeWire + `libx264` 4:4:4 / NVENC / VA-API | Xvnc | Xrdp / VNC | Built-in X server | X11 / PipeWire + GStreamer | KMS / X11 / NVENC / VA-API | X11 / Wayland | Windows / macOS |

> **Note:** Blood (`v0.0.28`) and its TLS 1.3 / QUIC stack (`vtls`) are pre-alpha and unaudited. Treat `rhage` as experimental software, not a hardened internet-facing security boundary.

---

## Architecture & Workflows

### 1. End-to-End 4:4:4 Streaming & Input Pipeline

```mermaid
flowchart LR
  subgraph Host["Host Capture & Hardware Encode"]
    direction TB
    MAC["macOS Apple Silicon<br/>ScreenCaptureKit 120Hz<br/>Metal 444f GPU CSC<br/>VideoToolbox HEVC 4:4:4"]
    LIN["Linux X11 / Wayland<br/>X11 MIT-SHM / PipeWire<br/>libx264 High 4:4:4<br/>dlopen NVENC / VA-API"]
    AUD["Audio & Cursor<br/>dlopen libopus 48kHz<br/>FNV-1a RGBA Cursor 0x09"]
  end

  subgraph Core["Pure-Blood Core (apps/rhage)"]
    direction TB
    FLOW["FlowController & Pacer<br/>AdaptiveScale + 3-Queue FanoutHub"]
    FEC["Cauchy GF(2^8) MDS FEC<br/>Gilbert-Elliott Burst Adaptation"]
    WT["HTTP/3 WebTransport<br/>vtls TLS 1.3 + QUIC v1 + STUN/ICE<br/>sendmmsg / sendmsg_x"]
    WS["HTTP/1.1 + RFC 6455 WS<br/>Constant-Time Token Auth<br/>Embedded Web Assets"]
  end

  subgraph Browser["Browser Client (<rhage-viewer> Web Worker)"]
    direction TB
    WASM["Zero-Import Blood WASM<br/>13.4 KiB Cauchy Recover"]
    DEC["Hardware WebCodecs<br/>VideoDecoder -> OffscreenCanvas<br/>WebAudio Opus Player"]
    INP["Compact Binary Input<br/>0x02 Mouse / 0x03 Btn<br/>0x04 Scroll / 0x05 Keysym"]
  end

  MAC --> FLOW
  LIN --> FLOW
  AUD --> WT
  AUD --> WS
  FLOW --> FEC
  FEC -- "0x53 UDP datagrams <= 1150B" --> WT
  FLOW -- "0x06 Annex-B fallback" --> WS
  WT ==> WASM
  WS -. "automatic fallback" .-> DEC
  WASM --> DEC
  INP -- "unidirectional / WS" --> WT
  INP --> WS
  WT -. "CGEvent / XTest / uinput" .-> Host
```

### 2. Connection Handshake, WebTransport Upgrade & Telemetry Loop

```mermaid
sequenceDiagram
  participant B as Browser (<rhage-viewer>)
  participant H as HTTP/WS Server (:8080)
  participant Q as QUIC/H3 WebTransport (:8443/udp)
  participant E as Capture & Encoder Engine

  B->>H: GET /wt-cert-hash (Bearer / cookie auth)
  H-->>B: { url, sha256(13d P-256 leaf cert), expires_at }

  alt UDP reachable (default fast path)
    B->>Q: QUIC v1 + TLS 1.3 (serverCertificateHashes) + H3 CONNECT /wt
    Q-->>B: 200 OK (WebTransport session open)
  else UDP blocked / corporate firewall
    B->>H: GET /ws (RFC 6455 upgrade + Origin check)
    H-->>B: 101 Switching Protocols
  end

  Q->>E: Lazy-init capture + encoder on first viewer
  Q-->>B: JSON hello (codec, chroma 444, geometry, fps)

  loop Every Frame (up to 60/120 fps)
    E->>Q: 0x06 Annex-B IDR/P frame + 0x04 Opus + 0x09 Cursor
    Q-->>B: 0x53 Cauchy FEC datagrams (K data + R parity)
    B->>B: Blood WASM FEC recover -> HW VideoDecoder -> Canvas
    B-->>Q: JSON ack (RTT, loss rate, decode time, viewport size)
    Q->>E: Adjust FEC parity ratio, bitrate, CRF, or XRandR/Metal scale
  end
```

### 3. Zero-Retransmit Bursty Packet Loss Recovery (Cauchy `GF(2^8)` FEC)

```mermaid
flowchart LR
  F["Encoded 4:4:4 Frame<br/>(0x06 Annex-B)"] --> S["Split into K Data Shards<br/>(<= 1150 B MTU, up to 16 blocks)"]
  S --> E["Cauchy GF(2^8) Matrix Encode<br/>Generate R Parity Shards<br/>(R adapts to Gilbert-Elliott bursts)"]
  E --> N["Unreliable QUIC Datagrams<br/>20% loss, burst len = 4"]
  N -- "Any K of K+R shards arrive" --> W["13.4 KiB Zero-Import Blood WASM<br/>pulse_cauchy_recover()"]
  W --> D["Exact Original Frame Restored<br/>Zero Retransmit RTT Stall"]
  D --> V["Hardware WebCodecs VideoDecoder"]
```

---

## Measured Performance

Measured on Apple M5 (`macOS arm64`, Blood `v0.0.28`) and Headless Chrome `159.0.8154.6`:

| Metric | Measured Result |
| --- | --- |
| Release binary size (`macOS arm64`) | **`2.34 MB`** (system frameworks only, zero third-party dylibs) |
| Cold start to `/health` (p50) | **`17.49 ms`** |
| Idle RSS (p50) | **`9.78 MB`** |
| Active 1080p60 HEVC 4:4:4 peak RSS | **`36.72 MB`** |
| Live Chrome 159 WebTransport (`--demo --demo-audio`) | **`58.0 fps`**, **`17.98 ms`** median glass-to-glass latency (`209/209` barcodes, `0` freezes) |
| 20% bursty UDP loss (`burst=4`, `s2c` & bidirectional) | **`0` QUIC stalls**, steady `234-282 pkt/s`, `33-35` live WASM FEC recoveries per 5s, `0` stream fallbacks |
| Metal `444f` GPU CSC (720p) | **`474 us`** |
| VideoToolbox HW HEVC 4:4:4 (1080p) | **`3.08 ms/frame`** (`chroma_format_idc=3`) |
| Linux `libx264` High 4:4:4 Predictive | **`1.15 ms/frame`** (`-83.3%` intra-refresh recovery peak vs full IDR) |
| Browser Cauchy FEC WASM (`web/pulse-fec.wasm`) | **`13.4 KiB`**, `0` host imports |

Full benchmark tables, methodology, and reproducible CLI commands are in [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

---

## Quick Start

### Install

```bash
# Shell installer (macOS arm64, Linux x86_64/aarch64)
curl -fsSL https://raw.githubusercontent.com/Zingzy/rhage/main/scripts/install.sh | sh

# Homebrew (macOS)
brew install zingzy/tap/rhage

# Docker (Ubuntu 22.04 + Xvfb + Openbox + xterm, multi-arch amd64/arm64)
docker run --rm -p 8080:8080/tcp -p 8443:8443/udp \
  -e RHAGE_TOKEN=auto ghcr.io/zingzy/rhage:latest
```

### Run

```bash
# Probe hardware encoders, Metal/X11/GPU/Opus, TCC permissions, and 13d P-256 cert gen
rhage doctor

# Start view-only on localhost with auto-generated 192-bit token
rhage serve --listen 127.0.0.1:8080 --wt-port 8443 --token auto

# Headless demo stream with synthetic 440Hz Opus audio (no display or TCC required)
rhage serve --demo --demo-audio --listen 127.0.0.1:8080 --wt-port 8443 --token auto

# Enable mouse, keyboard, and scroll input injection on macOS (off by default)
rhage serve --allow-input --token auto
```

### Embed in Any Web App (`@zingzy/rhage-client`)

```html
<script type="module" src="/rhage-viewer.js"></script>
<rhage-viewer
  ws-url="ws://127.0.0.1:8080/ws"
  wt-cert-hash-url="/wt-cert-hash"
  token="YOUR_TOKEN"
  auto-connect>
</rhage-viewer>
```

Or programmatically with TypeScript types (`web/index.d.ts`):

```ts
import { RhageClient } from "@zingzy/rhage-client";

const client = new RhageClient({
  canvas: document.querySelector("canvas")!,
  wsUrl: "ws://127.0.0.1:8080/ws",
  wtCertHashUrl: "/wt-cert-hash",
  fecWasmUrl: "/rhage-fec.wasm",
  token: "YOUR_TOKEN",
});
client.connect();
```

---

## Wire Protocol

| Opcode | Direction | Format |
| --- | --- | --- |
| `0x06` | S->C | 32-byte LE video header + Annex-B H.264/HEVC (`4:4:4` or `4:2:0`) |
| `0x53` | S->C | 20-byte LE Cauchy FEC shard header (single and multi-block up to 16 blocks, `<= 1150 B` MTU) |
| `0x04` | S->C | 20-byte LE audio header + Opus (`codec=2`) or PCM16LE (`codec=1`) @ 48 kHz stereo |
| `0x09` | S->C | 13-byte LE hardware cursor header + straight RGBA8888 (FNV-1a deduplicated) |
| `0x02`/`0x03`/`0x04`/`0x05` | C->S | Compact binary mouse move, button, scroll, and X11 keysym events |

<details>
<summary>Workspace Layout</summary>

```text
packages/
  proto/            # caps: []  Wire codecs (0x02/0x03/0x04/0x05/0x06/0x09/0x53, barcode, 24 JSON msgs)
  fec/              # caps: []  Cauchy GF(2^8) MDS FEC + adaptive Gilbert-Elliott (native + wasm32)
  flow/             # caps: []  FlowController, PacketPacer, AdaptiveScale, 3-queue ViewerQueue/FanoutHub
  ws_server/        # Pure-Blood HTTP/1.1 + RFC 6455 WS + auth/CORS + semantic_bridge + embedded web/
  webtransport/     # Pure-Blood vtls + QUIC v1 + HTTP/3 + WebTransport + 13d P-256 cert + STUN/ICE + sendmmsg
  capture_macos/    # Thin -fobjc-arc FFI: ScreenCaptureKit 120Hz, Metal 444f, VideoToolbox HEVC 4:4:4, CGEvent, Opus
  capture_linux/    # Thin C11 FFI: libx264 High 4:4:4 (v8_engine.c), X11/uinput, dlopen Opus/NVENC/VA-API/PipeWire
apps/
  rhage/            # Unified serve + doctor CLI (lazy capture init, SIGINT/SIGTERM graceful teardown)
web/                # Zero-dep WebCodecs browser SDK (<rhage-viewer>, worker <= 420 lines)
tests/parity/       # Golden wire-parity harness, bursty UDP loss proxy, benchmark runner
```

</details>

---

## Standalone Blood Packages

Three of `rhage`'s core networking and erasure-coding stacks are also published as standalone Blood `v0.0.28` packages:

- [`Zingzy/blood-fec`](https://github.com/Zingzy/blood-fec) - Pure sans-I/O `GF(2^8)` Cauchy MDS FEC + adaptive Gilbert-Elliott controller (`caps: []`, compiles to a zero-import `wasm32-unknown-unknown` codec)
- [`Zingzy/blood-ws-server`](https://github.com/Zingzy/blood-ws-server) - Pure-Blood HTTP/1.1 + RFC 6455 WebSocket server with constant-time token auth and Origin validation
- [`Zingzy/blood-webtransport`](https://github.com/Zingzy/blood-webtransport) - Experimental pure-Blood HTTP/3 WebTransport server (`vtls` TLS 1.3 + QUIC v1 + HTTP/3 + 13-day ECDSA P-256 cert + STUN/ICE + batched UDP)

---

## Building from Source

Requires **Blood `v0.0.28`** (`./scripts/install-blood.sh`), Clang 16+, `wasm-ld`, and Node.js 20+ (only for `gen_assets.mjs` and SDK/parity tests).

```bash
# Run cross-platform Blood tests (109 tests) + full local workspace suite (134 tests)
make test-core
blood test

# Run Web SDK suite (14 tests)
make test-sdk

# Build zero-import Blood WASM Cauchy FEC + sync embedded assets
make build-wasm

# Build native release binary
make build-macos   # macOS arm64 -> bin/rhage
make build-linux   # Linux x86_64/arm64 (glibc 2.35 compatible) -> bin/rhage

# Run golden wire-parity harness
make test-parity
```

---

## Security & Contributing

- Security model and responsible disclosure: [.github/SECURITY.md](.github/SECURITY.md)
  - Constant-time SHA-256 token auth (`?token=`, `Authorization: Bearer`, `HttpOnly` `rhage_token` cookie, `SameSite=None; Secure` behind HTTPS/`X-Forwarded-Proto: https`)
  - Origin-vs-Host validation on cookie-authenticated `/ws` upgrades and mutating endpoints
  - `--listen` bind address strictly governs both HTTP/WS TCP and WebTransport UDP sockets
  - macOS defaults to `--allow-input=false` (view-only) and never triggers TCC permission prompts on preflight
- Contributing guidelines: [.github/CONTRIBUTING.md](.github/CONTRIBUTING.md)

## License

[MIT](LICENSE)
