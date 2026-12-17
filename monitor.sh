#!/bin/bash
set -euo pipefail

pio_bin="$(command -v pio)"
read -r pio_shebang < "$pio_bin"
pio_python="${pio_shebang#\#!}"
exec "$pio_python" -u - "${1:-/dev/cu.usbmodem3101}" <<'PY'
import sys
import time

import serial

port = sys.argv[1]
print(f"Watching {port}. Press Ctrl-C to stop.")
while True:
    try:
        device = serial.Serial(baudrate=115200, timeout=0.5)
        device.port = port
        device.dtr = False
        device.rts = False
        with device:
            print(f"Connected to {port}")
            while True:
                data = device.read(device.in_waiting or 1)
                if data:
                    sys.stdout.buffer.write(data)
                    sys.stdout.buffer.flush()
    except (serial.SerialException, OSError):
        time.sleep(0.4)
    except KeyboardInterrupt:
        break
PY
