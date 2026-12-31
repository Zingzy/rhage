#!/usr/bin/env bash
set -euo pipefail

BLOOD_VERSION="${BLOOD_VERSION:-v0.0.28}"
BLOOD_VER_NUM="${BLOOD_VERSION#v}"
BLOOD_INSTALL_URL="https://raw.githubusercontent.com/anomalyco/blood/${BLOOD_VERSION}/tools/install/install.sh"

OS="$(uname -s)"
ARCH="$(uname -m)"

case "${OS}-${ARCH}" in
  Darwin-arm64|Linux-x86_64|Linux-aarch64|Linux-arm64)
    ;;
  *)
    echo "install-blood: unsupported platform ${OS}-${ARCH} (expected macOS arm64, Linux x86_64, or Linux aarch64)" >&2
    exit 1
    ;;
esac

if [ "${BLOOD_FORCE:-0}" != "1" ] && command -v blood >/dev/null 2>&1; then
  CURRENT="$(blood --version 2>/dev/null || true)"
  if echo "$CURRENT" | grep -Eq "blood ${BLOOD_VER_NUM}([^0-9]|$)"; then
    echo "install-blood: already installed (${CURRENT})"
    exit 0
  fi
fi

TMP_SCRIPT="$(mktemp "${TMPDIR:-/tmp}/blood-install.XXXXXX.sh")"
trap 'rm -f "$TMP_SCRIPT"' EXIT

echo "install-blood: fetching pinned Blood ${BLOOD_VERSION} installer for ${OS}-${ARCH}..."
curl -fsSL "$BLOOD_INSTALL_URL" -o "$TMP_SCRIPT"
chmod +x "$TMP_SCRIPT"

BLOOD_VERSION="$BLOOD_VERSION" sh "$TMP_SCRIPT"

for bin_dir in "$HOME/.local/bin" "$HOME/.blood/bin" "/usr/local/bin"; do
  if [ -x "$bin_dir/blood" ]; then
    export PATH="$bin_dir:$PATH"
    break
  fi
done

if ! command -v blood >/dev/null 2>&1; then
  echo "install-blood: blood binary not found on PATH after install; add \$HOME/.local/bin or \$HOME/.blood/bin to PATH" >&2
  exit 1
fi

INSTALLED="$(blood --version 2>/dev/null || true)"
echo "install-blood: ready (${INSTALLED})"
