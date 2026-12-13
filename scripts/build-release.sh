#!/usr/bin/env bash
# Builds the firmware and writes release files to dist/:
#   pixelbridge-esp32-<version>-factory.bin  complete image, flash at 0x0 (erases WiFi settings)
#   pixelbridge-esp32-<version>-app.bin      application only, flash at 0x10000 (keeps WiFi settings)
#   SHA256SUMS.txt
# Usage: scripts/build-release.sh [version]     (default: 0.8.0-dev)
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION="${1:-0.8.0-dev}"
PIO="${PIO:-pio}"
BUILD=.pio/build/esp32
NAME="pixelbridge-esp32-${VERSION}"

PLATFORMIO_BUILD_FLAGS="-DFW_VERSION='\"${VERSION}\"'" "$PIO" run -e esp32

BOOT_APP0="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
rm -rf dist && mkdir -p dist
"$PIO" pkg exec -p tool-esptoolpy -- esptool.py --chip esp32 merge_bin \
  -o "dist/${NAME}-factory.bin" --flash_mode dio --flash_freq 40m --flash_size 4MB \
  0x1000 "$BUILD/bootloader.bin" \
  0x8000 "$BUILD/partitions.bin" \
  0xe000 "$BOOT_APP0" \
  0x10000 "$BUILD/firmware.bin"
cp "$BUILD/firmware.bin" "dist/${NAME}-app.bin"
(cd dist && sha256sum ./*.bin 2>/dev/null || shasum -a 256 ./*.bin) | sed 's# \./# #' > dist/SHA256SUMS.txt
ls -l dist
