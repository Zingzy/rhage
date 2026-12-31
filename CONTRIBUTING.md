# Contributing to Rhage

Pull requests and bug reports are welcome. Rhage is a single-binary pure-Blood remote desktop server with thin native OS/encoder shims and a zero-dependency WebCodecs browser SDK.

## Prerequisites

- Blood `v0.0.28` (`./scripts/install-blood.sh`) + Clang 16+ and `wasm-ld`
- Node.js 20+ (only for `web/test-sdk.mjs`, `packages/ws_server/gen_assets.mjs`, and `tests/parity/`)
- **Linux**: `libx264-dev`, `libx11-dev`, `libxext-dev`, `libxdamage-dev`, `libxfixes-dev`, `libxrandr-dev`, `libxtst-dev`, `pkg-config`, and optionally `libopus0` and `xsel`/`xclip`
- **macOS**: Xcode Command Line Tools on Apple Silicon (macOS 14+)

## Development workflow

1. Edit the browser client only inside `web/`.
2. Rebuild the Blood WASM FEC module and regenerate embedded server assets:

```bash
make build-wasm
node packages/ws_server/gen_assets.mjs
```

3. Run core tests, SDK tests, and build `bin/rhage`:

```bash
make test-core
make test-sdk
make build-macos   # or: make build-linux
```

## Architecture rules

- **Pure Blood first, zero Go.** Protocol (`packages/proto`), Cauchy FEC (`packages/fec`), flow control (`packages/flow`), HTTP/WebSocket (`packages/ws_server`), QUIC/HTTP3/WebTransport + STUN/ICE (`packages/webtransport`), and the unified CLI (`apps/rhage`) are pure Blood `v0.0.28`.
- **Zero pixel WASM in the browser.** Video decoding stays on native browser `WebCodecs`. The only WASM file is the 7.9 KiB zero-import Blood Cauchy FEC decoder (`rhage-fec.wasm` / `pulse-fec.wasm`), and it stays optional with a pure JS fallback.
- **One client SDK for every host.** Both macOS and Linux builds of `rhage` speak the exact same wire headers (`0x06` video, `0x04` 20-byte audio, `0x09` cursor, `0x53` FEC) and embed the exact same files from `web/`.
- **Keep `web/pulse-video-worker.js` under 420 lines.** `web/test-sdk.mjs` enforces this budget in CI so the worker stays readable and fast to parse.
- **Safe defaults.** Experimental perception tricks (`scrollTimewarp`, `localEcho`, `autoResize`) stay off by default unless explicitly opted in. Remote audio starts muted until user interaction. On macOS, input injection stays disabled (`--allow-input=false`) unless explicitly enabled.

## Testing expectations

- Every Blood package must pass `blood check`, `blood lint`, and `blood test`.
- C11 shims in `packages/capture_linux/native/` must compile cleanly under `-std=c11 -Wall -Wextra -Werror` and pass `v8_engine.c` standalone selftest.
- Objective-C shims in `packages/capture_macos/native/` must compile cleanly under `-O3 -fobjc-arc -Wall -Wextra`.
- Client SDK changes must pass `node web/test-sdk.mjs` and golden wire-parity (`make test-parity`).
