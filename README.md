# rhage

Single-binary **4:4:4** remote desktop server and zero-dependency WebCodecs browser SDK, written in **Blood (`v0.0.28`)** with thin OS capture/encoder shims.

Zero Go. Zero `quiche`/`ngtcp2`/OpenSSL. Zero pixel-decoding WASM in the browser.

- **2.34 MB** single macOS Apple Silicon binary (links only Apple system frameworks + `libSystem` + `libobjc`)
- **Pure-Blood HTTP/3 WebTransport** (`vtls` TLS 1.3 + QUIC v1 + HTTP/3 + STUN/ICE + 13-day ECDSA P-256 leaf cert + batched `sendmmsg`/`sendmsg_x`)
- **Pure-Blood HTTP/1.1 + RFC 6455 WebSocket** fallback with embedded browser SDK
- **True 4:4:4 chroma**: Apple Silicon VideoToolbox HW HEVC 4:4:4 (`chroma_format_idc=3`, Metal `444f` GPU shader) on macOS; `libx264` High 4:4:4 Predictive + `dlopen` NVENC / VA-API / PipeWire on Linux
- **Cauchy GF(2^8) MDS FEC** over WebTransport datagrams (native Blood server + **zero-import Blood WASM** client accelerator, pure JS fallback)
- **Glass-to-glass latency**: `17.98 ms` median over WebTransport into Chrome 159 at 58 fps (`0` freezes)

![4:2:0 vs 4:4:4 chroma comparison](docs/assets/chroma-420-vs-444.png)

---

## Blood `rhage` vs Go `pulse` (Measured on Apple M5, macOS arm64)

Measured head-to-head against the stripped Go baseline (`Zingzy/pulse@dcaf367`) using `tests/parity/bench-compare.mjs` (`--runs 5 --pings 50`) and 3-second live HEVC 4:4:4 streaming:

| Metric | Go `pulse` (`dcaf367`) | Blood `rhage` (`v0.0.28`) | Delta |
| --- | ---: | ---: | ---: |
| macOS `arm64` binary size | `8.27 MB` | **`2.34 MB`** | **3.5x smaller** |
| Cold start to `/health` (p50) | `18.42 ms` | **`17.49 ms`** | **-5.0%** |
| Idle RSS (p50) | `15.89 MB` | **`9.78 MB`** | **-38.5% RAM** |
| WS ping p50 / p95 | `0.06 / 0.12 ms` | **`0.06 / 0.09 ms`** | **-25% p95** |
| Active 720p60 HEVC 4:4:4 peak RSS | `40.78 MB` | **`36.50 MB`** | **-10.5% RAM** |
| Active 1080p60 HEVC 4:4:4 peak RSS | `42.31 MB` | **`36.72 MB`** | **-13.2% RAM** |
| External runtime libraries (`otool -L`) | System only | System only | Zero 3rd-party dylibs |

Live Chrome 159 E2E (`--demo --demo-audio`, pure-Blood WebTransport):
- **Clean link:** `58.0 fps`, `17.98 ms` p50 glass-to-glass barcode latency (`209/209` valid), `0` freezes >100ms, `0` skips, `fecWasmLoaded=true`, `audioFrames=169`.
- **20% bursty UDP loss (`burst=4`, both `s2c` and bidirectional via `udp-loss-proxy.mjs`):** steady `234-282 pkt/s` QUIC datagram delivery with zero stalls, live WASM Cauchy FEC recovery (`33-35` recovered frames in 5s), `wtUniFallbacks=0`.

Full tables, native Metal/VideoToolbox/`libx264`/WASM microbenchmarks, and reproducibility commands live in [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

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
# Check hardware encoders, Metal/X11/GPU/Opus, TCC permissions, and 13d P-256 cert gen
rhage doctor

# Start view-only on localhost with auto-generated 192-bit token
rhage serve --listen 127.0.0.1:8080 --wt-port 8443 --token auto

# Headless demo stream with synthetic 440Hz Opus audio (no display/TCC required)
rhage serve --demo --demo-audio --listen 127.0.0.1:8080 --wt-port 8443 --token auto

# Enable mouse/keyboard/scroll input injection on macOS (off by default)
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

## Architecture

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
web/                # Zero-dep WebCodecs browser SDK (<rhage-viewer> / <pulse-viewer>, worker <= 420 lines)
tests/parity/       # Golden wire-parity harness, bursty UDP loss proxy, Go-vs-Blood benchmark script
```

### Wire Protocol

| Opcode | Direction | Format |
| --- | --- | --- |
| `0x06` | S->C | 32-byte LE video header + Annex-B H.264/HEVC (`4:4:4` or `4:2:0`) |
| `0x53` | S->C | 20-byte LE Cauchy FEC shard header (single & multi-block up to 16 blocks, <= 1150B MTU) |
| `0x04` | S->C | 20-byte LE audio header + Opus (`codec=2`) or PCM16LE (`codec=1`) @ 48 kHz stereo |
| `0x09` | S->C | 13-byte LE hardware cursor header + straight RGBA8888 (FNV-1a deduplicated) |
| `0x02`/`0x03`/`0x04`/`0x05` | C->S | Compact binary mouse move, button, scroll, and X11 keysym events |

---

## Building from Source

Requires **Blood `v0.0.28`** (`./scripts/install-blood.sh`), Clang 16+, `wasm-ld`, and Node.js 20+ (only for `gen_assets.mjs` and SDK/parity tests).

```bash
# Run pure Blood core tests (<1s) + full workspace suite (134 tests)
make test-core
blood test

# Run Web SDK suite (14 tests)
make test-sdk

# Build zero-import Blood WASM Cauchy FEC + sync embedded assets
make build-wasm

# Build native release binary
make build-macos   # macOS arm64 -> bin/rhage
make build-linux   # Linux x86_64/arm64 (glibc 2.35 compatible) -> bin/rhage

# Run golden wire-parity & Go-vs-Blood benchmarks
make test-parity
make bench-vs-go
```

---

## Standalone Blood Packages

Three of `rhage`'s core networking and erasure-coding stacks are also published as standalone Blood `v0.0.28` packages:

- [`Zingzy/blood-fec`](https://github.com/Zingzy/blood-fec) - Pure sans-I/O GF(2^8) Cauchy MDS FEC + adaptive Gilbert-Elliott controller (`caps: []`, compiles to a zero-import `wasm32-unknown-unknown` codec)
- [`Zingzy/blood-ws-server`](https://github.com/Zingzy/blood-ws-server) - Pure-Blood HTTP/1.1 + RFC 6455 WebSocket server with constant-time token auth and Origin validation
- [`Zingzy/blood-webtransport`](https://github.com/Zingzy/blood-webtransport) - Pure-Blood HTTP/3 WebTransport server (`vtls` TLS 1.3 + QUIC v1 + HTTP/3 + 13-day ECDSA P-256 cert + STUN/ICE + batched UDP)

---

## Security

See [SECURITY.md](SECURITY.md) for the full threat model:
- Constant-time SHA-256 token auth (`?token=`, `Authorization: Bearer`, `HttpOnly` `rhage_token` cookie, `SameSite=None; Secure` behind HTTPS/`X-Forwarded-Proto: https`)
- Origin-vs-Host validation on cookie-authenticated `/ws` upgrades and mutating endpoints
- `--listen` bind address strictly governs both HTTP/WS TCP and WebTransport UDP sockets
- macOS defaults to `--allow-input=false` (view-only) and never triggers TCC permission prompts on preflight

## License

[MIT](LICENSE)
