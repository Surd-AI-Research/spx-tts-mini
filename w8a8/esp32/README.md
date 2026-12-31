# SPX TTS Mini on ESP32-S3 and ESP32-P4

Both boards run [SPX TTS Frontend Lite](../../spx_tts_frontend), synthesize Mandarin and English on the device and stream 24 kHz mono audio to an ES8311 codec. The [playground](../../README.md#esp32-streaming) sends text, playback controls and voice data over USB.

| Hardware | ESP32-S3 | ESP32-P4 |
| --- | --- | --- |
| CPU | Dual core, 240 MHz | Revision 3.x, 400 MHz |
| Flash / PSRAM | 16 MiB / 8 MiB octal | 16 MiB / 32 MiB |
| Serial connection | Native USB Serial/JTAG | UART0 via USB, 115200 8N1 |
| ES8311 SDA / SCL | GPIO 11 / 10 | GPIO 7 / 8 |
| I²S MCLK / BCLK / WS / DOUT | GPIO 12 / 13 / 14 / 16 | GPIO 13 / 12 / 10 / 9 |
| Amplifier enable | I²C expander 0x20, bit 0 of registers 0x03 and 0x07 | GPIO 53, active high |

Check the wiring before powering the speaker. Volume starts at 100%. Send `a030` to set it to 30% before playback.

## Build and install

From the repository root, initialize the frontend and download all four W8A8 voices in your Python environment. For private downloads, sign in with `hf auth login`.

```sh
git submodule update --init --recursive
python -m pip install 'huggingface_hub>=0.34,<2'
python download.py all --precision w8a8
```

Activate ESP-IDF 5.5.4 with the toolchain for your board. The component manager supplies `espressif/esp_codec_dev` 1.6.2. Choose the matching build command.

```sh
cd w8a8/esp32
idf.py -B build/esp32s3 -DIDF_TARGET=esp32s3 build
idf.py -B build/esp32p4 -DIDF_TARGET=esp32p4 build
```

The build checks the four voice hashes against [voices.json](../../voices.json). Each target has its own configuration and `spx_tts_mini.bin` under `build/`.

**Back up the entire flash and verify the backup before installing.** A full install writes the bootloader, [partition table](partitions.csv), factory application at `0x10000`, K01 at `0x500000` and E06 at `0xa80000`. It can overwrite existing firmware and data. For a dedicated board, set `TARGET` to `esp32s3` or `esp32p4` and `PORT` to its serial device.

```sh
idf.py -B "build/${TARGET:?}" -DIDF_TARGET="$TARGET" -p "${PORT:?}" flash
```

## Switch voices

Start the [playground](../../README.md#esp32-streaming), click a voice, then press **Play**. K01 and E06 are always available from flash. E01 and TW02 load from the computer over USB. The firmware checks each block and the complete voice before use. Switching voices leaves flash unchanged.

- **ESP32-S3** holds one active voice in PSRAM. Returning to E01 or TW02 after another selection transfers its weights again.
- **ESP32-P4** keeps each loaded voice in PSRAM until reset. Switching back to a cached voice only sends the selection command.

The [serial client](../../examples/esp32/board.py) implements transfer, playback and stop. Send `?` to inspect the active voice and cache. A controlled playback request accepts up to 1,280 UTF-8 text bytes, speech rate 75–130%, pitch −5 to +5 semitones and intonation 60–150%. Send `!` during playback to stop.

## Optional upgrade from a dual-voice ESP32-S3

Use this only with the previous dual-voice firmware on the same 16 MiB ESP32-S3, the exact partition table above and a trusted full flash backup. Secure Boot and flash encryption must be disabled. Keep backups and merged images private and outside the checkout. For a fresh board use the full install above.

In your Linux playground environment, set `PORT` to the native USB Serial/JTAG device and `BACKUP` to the absolute path of the original flash dump. From the repository root, build a candidate image that changes only the factory application.

```sh
python -m pip install esptool==4.14.0
python - "${BACKUP:?}" <<'PY'
import os
import sys
from pathlib import Path

old = Path(sys.argv[1]).read_bytes()
app = Path("w8a8/esp32/build/esp32s3/spx_tts_mini.bin").read_bytes()
if len(old) != 0x1000000 or not 0 < len(app) <= 0x4f0000:
    raise SystemExit("Invalid flash dump or application size")
os.umask(0o077)
with Path(sys.argv[1]).with_name("s3-upgrade.bin").open("xb") as target:
    target.write(old[:0x10000] + app.ljust(0x4f0000, b"\xff") + old[0x500000:])
PY
python examples/esp32/server.py --s3 "${PORT:?}" \
  --s3-image "$(dirname "$BACKUP")/s3-upgrade.bin" \
  --s3-baseline "$(sha256sum "$BACKUP" | cut -d ' ' -f1)"
```

Selecting E01 or TW02 in upgrade mode initiates a firmware write. The server verifies the board, saves a fresh full backup under `~/.local/share/spx-tts-mini/backups/`, checks the baseline, writes only the application and verifies the resulting flash. Keep USB connected until the device restarts and reports ready.

[Source credits and changes](../src/UPSTREAM.md) · [Upstream license](../src/LICENSE)
