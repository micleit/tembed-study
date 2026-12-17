#!/bin/bash
set -euo pipefail

cd "$(dirname "$0")"
port="${1:-/dev/cu.usbmodem3101}"
packages="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages"
build=".pio/build/tembed"
pio_bin="$(command -v pio)"
read -r pio_shebang < "$pio_bin"
pio_python="${pio_shebang#\#!}"

exec "$pio_python" "$packages/tool-esptoolpy/esptool.py" \
    --chip esp32s3 --port "$port" --baud 115200 \
    --before default_reset --after hard_reset write_flash \
    --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0 "$build/bootloader.bin" \
    0x8000 "$build/partitions.bin" \
    0xe000 "$packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin" \
    0x10000 "$build/firmware.bin"
