# Benchmarks

Measured numbers for `rhage`, compared against the stripped Go baseline (`Zingzy/pulse@dcaf367`) and tested end-to-end against Chrome WebTransport under both clean and lossy UDP paths.

## Hardware and environment

| Component | Version / Spec |
| --- | --- |
| Machine | Apple M5 (`macOS arm64`) |
| Blood toolchain | Blood `v0.0.28` (`#43475fb3`) |
| Go reference baseline | `Zingzy/pulse@dcaf367` (stripped release build) |
| Browser client | Headless Chrome `159.0.8154.6` |

## Blood `rhage` vs Go `pulse`

Head-to-head runs via `tests/parity/bench-compare.mjs --runs 5 --pings 50` plus 3-second active HEVC 4:4:4 streaming at 60 fps (`--demo`):

| Metric | Go `pulse` (`dcaf367`) | Blood `rhage` (`v0.0.28`) | Delta |
| --- | ---: | ---: | ---: |
| macOS `arm64` binary size | `8.27 MB` | `2.34 MB` | 3.5x smaller |
| Cold start to `/health` (p50) | `18.42 ms` | `17.49 ms` | -5.0% |
| Idle RSS (p50) | `15.89 MB` | `9.78 MB` | -38.5% RAM |
| WS ping p50 / p95 | `0.06 / 0.12 ms` | `0.06 / 0.09 ms` | -25.0% p95 |
| Active 720p60 HEVC 4:4:4 peak RSS | `40.78 MB` | `36.50 MB` | -10.5% RAM |
| Active 1080p60 HEVC 4:4:4 peak RSS | `42.31 MB` | `36.72 MB` | -13.2% RAM |
| External runtime libraries (`otool -L`) | System only | System only | Zero third-party dylibs |

The `rhage` binary links only Apple system frameworks, `libSystem`, and `libobjc`. No Go runtime, no OpenSSL, and no external QUIC or HTTP/3 library.

## Live Chrome 159 WebTransport E2E and bursty loss resilience

End-to-end streaming from `bin/rhage serve --demo --demo-audio` over pure-Blood HTTP/3 WebTransport into Headless Chrome `159.0.8154.6`. Loss runs route UDP datagrams through `tests/parity/udp-loss-proxy.mjs` using a Gilbert-Elliott burst model (`loss=0.20`, `burst-len=4`) over 5-second windows:

| Condition | Delivery / FPS | Latency / Recovery | Stability & Transport |
| --- | --- | --- | --- |
| Clean link (`--demo --demo-audio`) | `58.0 fps`, `audioFrames=169` | `17.98 ms` p50 glass-to-glass barcode (`209/209` valid) | `0` freezes >100 ms, `0` skips, `fecWasmLoaded=true` |
| 20% bursty UDP loss (`burst=4`, `s2c`) | `234-282 pkt/s` steady datagrams | `33-35` WASM Cauchy FEC frame recoveries in 5s | `0` stalls, `wtUniFallbacks=0` |
| 20% bursty UDP loss (`burst=4`, `both`) | `234-282 pkt/s` steady datagrams | `33-35` WASM Cauchy FEC frame recoveries in 5s | `0` stalls, `wtUniFallbacks=0` |

Glass-to-glass latency comes from the 80-bit visual barcode rendered into the top-left of every synthetic frame on the server (`metal_prep_darwin.m`) and decoded straight off the rendered browser canvas.

## Native hardware and pure-Blood microbenchmarks

| Subsystem | Measured Result | Details |
| --- | ---: | --- |
| Metal `444f` GPU CSC (`metal_prep_darwin.m`) | `474 us` | BGRA to biplanar full-range YCbCr 4:4:4 at 720p on Apple M5 |
| VideoToolbox HW HEVC 4:4:4 (`vt_encoder_darwin.m`) | `3.08 ms/frame` | 1080p hardware encode, HEVC Rext `chroma_format_idc=3` (`hvc1.4.10.L120.90`) |
| Linux `v8_engine.c` (`libx264` High 4:4:4) | `1.15 ms/frame` | `-83.3%` intra-refresh recovery peak vs full IDR keyframes |
| Blood WASM Cauchy FEC (`web/pulse-fec.wasm`) | `13.4 KiB` | `0` host imports, compiled from `packages/fec` (`wasm32-unknown-unknown`) |

## Chroma fidelity: 4:2:0 vs 4:4:4

Both halves below were captured live from a real Linux VM X11 desktop (Ubuntu 22.04, `Xvfb :99` at `1280x720`, Openbox, two `xterm` windows showing JetBrains Mono Blood code, `git diff`, and `rhage doctor`) streamed through `rhage serve --display :99` (`backend=linux-x11-x264`, `12000 kbps`) and decoded from raw `0x06` Annex-B H.264 streams with `ffmpeg` (`ffprobe` left: `--chroma 420`, `h264`, `High`, `yuvj420p`, `avc1.640028`; right: `--chroma 444`, `h264`, `High 4:4:4 Predictive`, `yuvj444p`, `avc1.F40028`), then zoomed 4x with nearest-neighbor scaling:

![4:2:0 vs 4:4:4 chroma comparison](assets/chroma-420-vs-444.png)

In `4:2:0`, halving U/V chroma planes to `640x360` visibly smears and desaturates 1px red `-` diff lines on dark crimson, magenta `@@` hunk headers, and red/magenta syntax tokens in 9pt code. In `4:4:4`, full `1280x720` chroma planes preserve every 1px glyph stroke cleanly.

## Reproducibility

Build the release binary and WASM FEC module first if `bin/rhage` is not already present:

```bash
make build-wasm
make build-macos   # or make build-linux
```

Run the Blood unit, simulation, and property suites:

```bash
make test-core
blood test
make test-sdk
```

Run the Go-vs-Blood binary size, startup, idle RSS, and WebSocket RTT comparison:

```bash
make bench-vs-go
# Or with explicit sample counts:
node tests/parity/bench-compare.mjs \
  --go /tmp/pulse-go-ref/bin/pulse \
  --blood bin/rhage \
  --runs 5 \
  --pings 50
```

Run the golden wire-parity harness against a running `rhage` instance:

```bash
bin/rhage serve --demo --demo-audio --listen 127.0.0.1:18774 --wt-port 18775 --token devtoken
PARITY_HTTP=http://127.0.0.1:18774 PARITY_TOKEN=devtoken make test-parity
```

Inject 20% bursty UDP packet loss (`burst=4`) in front of the WebTransport port (`s2c` or `both`):

```bash
# Server-to-client bursty loss
node tests/parity/udp-loss-proxy.mjs \
  --listen 127.0.0.1:18776 \
  --target 127.0.0.1:18775 \
  --loss 0.20 \
  --burst-len 4 \
  --dir s2c \
  --stats-interval 1000

# Bidirectional bursty loss
node tests/parity/udp-loss-proxy.mjs \
  --listen 127.0.0.1:18776 \
  --target 127.0.0.1:18775 \
  --loss 0.20 \
  --burst-len 4 \
  --dir both \
  --stats-interval 1000
```
