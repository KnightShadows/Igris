#!/usr/bin/env sh
set -eu

REPO="KnightShadows/Igris-Browser"
INSTALL_DIR="${HOME}/.igris/bin"

OS="$(uname -s)"
case "$OS" in
  Linux)
    ASSET="igris-linux-x64.tar.gz"
    ;;
  Darwin)
    ASSET="igris-macos-arm64.tar.gz"
    ;;
  *)
    echo "Unsupported OS: $OS" >&2
    exit 1
    ;;
esac

URL="https://github.com/${REPO}/releases/latest/download/${ASSET}"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "Installing Igris Browser for ${OS}..."
echo "Downloading ${URL} ..."

mkdir -p "$INSTALL_DIR"
curl -fsSL "$URL" -o "${TMP_DIR}/${ASSET}"
tar -xzf "${TMP_DIR}/${ASSET}" -C "$TMP_DIR"

if [ ! -f "${TMP_DIR}/igris" ]; then
  echo "Error: igris binary not found in archive." >&2
  exit 1
fi

install -m 0755 "${TMP_DIR}/igris" "${INSTALL_DIR}/igris"

echo ""
echo "Igris Browser installed to ${INSTALL_DIR}/igris"
case ":${PATH}:" in
  *":${INSTALL_DIR}:"*)
    echo "Run 'igris' to launch."
    ;;
  *)
    echo "Add it to your PATH with:"
    echo "  export PATH=\"${INSTALL_DIR}:\$PATH\""
    echo "Then run 'igris' to launch."
    ;;
esac
