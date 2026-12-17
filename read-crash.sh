#!/bin/bash
set -euo pipefail

cd "$(dirname "$0")"
port="${1:-/dev/cu.usbmodem3101}"
packages="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages"
pio_bin="$(command -v pio)"
read -r pio_shebang < "$pio_bin"
pio_python="${pio_shebang#\#!}"

# This is the coredump partition in the verified 16 MB partition table.
"$pio_python" "$packages/tool-esptoolpy/esptool.py" \
    --chip esp32s3 --port "$port" --baud 115200 \
    --before no_reset --after no_reset read_flash 0xff0000 0x10000 anki-crash.bin

"$pio_python" - <<'PY'
import struct
from pathlib import Path

data = Path("anki-crash.bin").read_bytes()
size = struct.unpack_from("<I", data)[0]
if 20 < size <= len(data) and b"\x7fELF" in data[:64]:
    print(f"Saved a {size}-byte crash dump to ~/tembed-study/anki-crash.bin")
else:
    print("The crash partition did not contain a recognizable ELF dump.")
PY
