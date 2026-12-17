# T-Embed Study

A study companion for the LILYGO T-Embed CC1101 with the dial on the right.

- **Anki Remote** pairs as the Bluetooth keyboard **T-Embed Anki**. Press the dial for Space or the side button for Again. Double-press the side button to open the exit prompt.
- **Timers** includes a one-shot countdown and a Pomodoro with configurable focus, short breaks, and long breaks. Pause either timer and turn the dial to adjust it in one-minute steps. Hold the dial during a Pomodoro to open Anki while the timer runs.
- **Settings** controls timer sound, the dial’s countdown and finish lights, and idle screen dimming. A battery percentage and charging icon appear in the header.
- **Sleep** puts the board in deep sleep. Press the side button to wake it.

## Build and flash

Build with PlatformIO.

```sh
pio run
```

For a first installation, the full upload writes the bootloader, partition table, and app. Replace the example port if your Mac assigns a different one.

```sh
./flash.sh /dev/cu.usbmodem3101
```

On a board already using the same partition table, use the app-only upload. Hold the rotary dial, tap RESET, and release the dial to enter download mode before running the script. Tap RESET again after verification.

```sh
./flash-app.sh /dev/cu.usbmodem3101
```

The UI uses bitmap glyphs from DejaVu Sans. The font license is in [DEJAVU-LICENSE.txt](DEJAVU-LICENSE.txt).
