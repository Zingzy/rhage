#!/bin/sh
set -eu

REPO="${RHAGE_REPO:-Zingzy/rhage}"
VERSION="${RHAGE_VERSION:-}"
INSTALL_DIR="${RHAGE_INSTALL_DIR:-/usr/local/bin}"

OS="$(uname -s)"
ARCH="$(uname -m)"

case "${OS}" in
  Darwin)
    case "${ARCH}" in
      arm64) ASSET="rhage-darwin-arm64.tar.gz" ;;
      *) echo "rhage install: unsupported macOS architecture: ${ARCH} (Apple Silicon arm64 only)" >&2; exit 1 ;;
    esac
    ;;
  Linux)
    case "${ARCH}" in
      x86_64|amd64) ASSET="rhage-linux-x86_64.tar.gz" ;;
      aarch64|arm64) ASSET="rhage-linux-aarch64.tar.gz" ;;
      *) echo "rhage install: unsupported Linux architecture: ${ARCH}" >&2; exit 1 ;;
    esac
    ;;
  *)
    echo "rhage install: unsupported OS: ${OS}" >&2
    exit 1
    ;;
esac

if [ -z "${VERSION}" ]; then
  API_URL="https://api.github.com/repos/${REPO}/releases/latest"
  VERSION="$(curl -fsSL "${API_URL}" | sed -n 's/.*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | head -n 1)"
  if [ -z "${VERSION}" ]; then
    echo "rhage install: failed to resolve latest release tag from ${API_URL}" >&2
    exit 1
  fi
fi

BASE_URL="https://github.com/${REPO}/releases/download/${VERSION}"
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/rhage-install.XXXXXX")"
trap 'rm -rf "${TMP_DIR}"' EXIT

echo "Downloading rhage ${VERSION} (${ASSET})..."
curl -fsSL "${BASE_URL}/${ASSET}" -o "${TMP_DIR}/${ASSET}"
curl -fsSL "${BASE_URL}/SHA256SUMS.txt" -o "${TMP_DIR}/SHA256SUMS.txt"

EXPECTED_SHA="$(awk -v f="${ASSET}" '$2 == f || $2 == "*"f {print $1; exit}' "${TMP_DIR}/SHA256SUMS.txt")"
if [ -z "${EXPECTED_SHA}" ]; then
  echo "rhage install: missing checksum for ${ASSET} in SHA256SUMS.txt" >&2
  exit 1
fi

if command -v sha256sum >/dev/null 2>&1; then
  ACTUAL_SHA="$(sha256sum "${TMP_DIR}/${ASSET}" | awk '{print $1}')"
elif command -v shasum >/dev/null 2>&1; then
  ACTUAL_SHA="$(shasum -a 256 "${TMP_DIR}/${ASSET}" | awk '{print $1}')"
else
  echo "rhage install: need sha256sum or shasum to verify release archive" >&2
  exit 1
fi

if [ "${ACTUAL_SHA}" != "${EXPECTED_SHA}" ]; then
  echo "rhage install: SHA-256 mismatch for ${ASSET} (expected ${EXPECTED_SHA}, got ${ACTUAL_SHA})" >&2
  exit 1
fi

tar -xzf "${TMP_DIR}/${ASSET}" -C "${TMP_DIR}"
BIN_SRC="${TMP_DIR}/rhage"
if [ ! -f "${BIN_SRC}" ]; then
  BIN_SRC="$(find "${TMP_DIR}" -maxdepth 2 -type f -name rhage | head -n 1)"
fi
if [ -z "${BIN_SRC}" ] || [ ! -f "${BIN_SRC}" ]; then
  echo "rhage install: rhage binary missing from ${ASSET}" >&2
  exit 1
fi

if [ ! -d "${INSTALL_DIR}" ]; then
  mkdir -p "${INSTALL_DIR}" 2>/dev/null || true
fi
if [ ! -w "${INSTALL_DIR}" ]; then
  INSTALL_DIR="${HOME}/.local/bin"
  mkdir -p "${INSTALL_DIR}"
fi

install -m 0755 "${BIN_SRC}" "${INSTALL_DIR}/rhage"
echo "Installed rhage ${VERSION} to ${INSTALL_DIR}/rhage"

if [ "${OS}" = "Darwin" ]; then
  echo "If macOS Gatekeeper blocks execution, run:"
  echo "  xattr -dr com.apple.quarantine ${INSTALL_DIR}/rhage"
  echo "Then verify Screen Recording & Accessibility permissions with:"
  echo "  ${INSTALL_DIR}/rhage doctor"
fi
