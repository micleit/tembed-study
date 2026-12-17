#!/bin/bash
set -euo pipefail

port="${1:-/dev/cu.usbmodem3101}"
packages="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages"
pio_bin="$(command -v pio)"
read -r pio_shebang < "$pio_bin"
pio_python="${pio_shebang#\#!}"
image_dir="$(mktemp -d)"
trap 'rm -rf -- "$image_dir"' EXIT
image="$image_dir/T_Embed_CC1101_black_screen_fix_20260605.bin"
url="https://raw.githubusercontent.com/Xinyuan-LilyGO/T-Embed-CC1101/master/firmware/${image##*/}"

curl --fail --location --show-error --output "$image" "$url"
"$pio_python" - "$image" <<'PY'
from pathlib import Path
import sys

image = Path(sys.argv[1]).read_bytes()
if (not 15 * 1024**2 <= len(image) <= 16 * 1024**2
        or image[0] != 0xE9 or image[12:14] != b"\x09\x00"
        or image[0x8000:0x8002] != b"\xaa\x50"):
    raise SystemExit("Download does not look like the merged ESP32-S3 factory image.")
PY

"$pio_python" "$packages/tool-esptoolpy/esptool.py" \
    --chip esp32s3 --port "$port" --baud 115200 --no-stub \
    --before no_reset --after no_reset write_flash --no-compress \
    --flash_size 16MB 0x0 "$image"
