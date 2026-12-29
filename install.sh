#!/usr/bin/env sh
set -eu

REPO="KnightShadows/Igris"
INSTALL_DIR="${HOME}/.igris/bin"

OS="$(uname -s)"
ARCH="$(uname -m)"
case "${OS}:${ARCH}" in
  Linux:x86_64|Linux:amd64)
    ASSET="igris-linux-x64.tar.gz"
    SAFE_LIB="libigris_safe.so"
    ;;
  Darwin:arm64|Darwin:aarch64)
    ASSET="igris-macos-arm64.tar.gz"
    SAFE_LIB="libigris_safe.dylib"
    ;;
  *)
    echo "Unsupported platform/architecture: ${OS} ${ARCH}" >&2
    echo "Only linux-x64 and macos-arm64 release binaries are published." >&2
    exit 1
    ;;
esac

URL="https://github.com/${REPO}/releases/latest/download/${ASSET}"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "Installing IGRIS for ${OS}..."
echo "Downloading ${URL} ..."

mkdir -p "$INSTALL_DIR"
curl -fsSL "$URL" -o "${TMP_DIR}/${ASSET}"
tar -xzf "${TMP_DIR}/${ASSET}" -C "$TMP_DIR"

if [ ! -f "${TMP_DIR}/igris" ]; then
  echo "Error: igris binary not found in archive." >&2
  exit 1
fi

install -m 0755 "${TMP_DIR}/igris" "${INSTALL_DIR}/igris"
if [ -f "${TMP_DIR}/${SAFE_LIB}" ]; then
  install -m 0644 "${TMP_DIR}/${SAFE_LIB}" "${INSTALL_DIR}/${SAFE_LIB}"
fi

EXPORT_LINE="export PATH=\"${INSTALL_DIR}:\$PATH\""
for rc in "${HOME}/.bashrc" "${HOME}/.zshrc"; do
  if [ -f "$rc" ] && ! grep -q ".igris/bin" "$rc"; then
    printf '\n# IGRIS\n%s\n' "$EXPORT_LINE" >> "$rc"
    echo "Added ${INSTALL_DIR} to ${rc}"
  fi
done

echo ""
echo "IGRIS installed to ${INSTALL_DIR}/igris"
case ":${PATH}:" in
  *":${INSTALL_DIR}:"*)
    echo "Run 'igris doctor' or 'igris --help' right now."
    ;;
  *)
    echo "Restart your shell (or run: ${EXPORT_LINE}), then run 'igris --help'."
    ;;
esac
