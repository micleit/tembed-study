#!/bin/bash
set -euo pipefail

cd "$(dirname "$0")"
port="${1:-/dev/cu.usbmodem3101}"
packages="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages"
pio_bin="$(command -v pio)"
read -r pio_shebang < "$pio_bin"
pio_python="${pio_shebang#\#!}"

# The bootloader and partition table have already been verified on this board.
exec "$pio_python" "$packages/tool-esptoolpy/esptool.py" \
    --chip esp32s3 --port "$port" --baud 115200 --no-stub \
    --before no_reset --after no_reset write_flash --no-compress \
    0x10000 .pio/build/tembed/firmware.bin
