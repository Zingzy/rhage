# Security policy

## Security model

Rhage streams a live desktop and can optionally inject keyboard, mouse, and clipboard events into the host OS. Treat a Rhage endpoint with the same care as SSH or VNC.

- **Authentication**: pass `--token <secret>` (or let Rhage generate one) whenever exposing the server outside `127.0.0.1`. Rhage exchanges `?token=` for an `HttpOnly` session cookie (`rhage_token`, with `pulse_token` compatibility; `SameSite=None; Secure` when served over HTTPS or behind an `X-Forwarded-Proto: https` reverse proxy). WebTransport `/wt` sessions also enforce `?token=` or `Authorization: Bearer` when a token is configured.
- **Input injection on macOS**: `rhage serve` on macOS defaults to `--allow-input=false` (view-only) and never bypasses macOS Screen Recording or Accessibility TCC prompts.
- **Network binding**: bind to `127.0.0.1` or a private overlay network (Tailscale, WireGuard, or an authenticated reverse proxy) unless you specifically intend to accept remote connections.
- **Self-signed WebTransport certificates**: Rhage generates an in-process 13-day ECDSA P-256 leaf certificate (`CA:FALSE`, within the W3C 14-day ceiling) for HTTP/3 WebTransport and pins its DER SHA-256 hash via `/wt-cert-hash`. Do not disable certificate verification in production clients.

## Reporting a vulnerability

If you find a security issue, please do not open a public GitHub issue with exploit details.

Instead, use GitHub's private vulnerability reporting ("Security" tab -> "Report a vulnerability") on this repository, and include:

- Affected component (`apps/rhage`, `packages/webtransport`, `packages/ws_server`, `packages/capture_macos`, `packages/capture_linux`, `packages/fec`, or `web/`)
- Reproduction steps or a minimal proof of concept
- Expected vs actual security boundary behavior

You can expect an acknowledgment within 72 hours.
