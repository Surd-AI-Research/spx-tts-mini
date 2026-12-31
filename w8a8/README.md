# SPX TTS Mini W8A8

One static W8A8 file per voice works with the CPU runner and the [ESP32-S3 and ESP32-P4 streaming example](esp32/). The model uses signed 8-bit weights and activations in quantized layers, with per-output weight scales and fixed activation scales. Normalization, residuals and audio synthesis still use floating point. Each file is 5,531,895 bytes, excluding the shared SPX TTS Frontend Lite assets.

## Run on a computer

From the repository root, follow the [quick start](../README.md#quick-start) to build the frontend and the CPU runner. Use the same input to compare desktop and embedded text processing.

```sh
python download.py E06 --precision w8a8
read -r -p "Text > " text
python -m spx_tts --voice E06 --precision w8a8 --text "$text" --out desktop.wav
python -m spx_tts --voice E06 --precision w8a8 --s3 --text "$text" --out device.wav
```

Default desktop processing supports `--lang zh` and `--lang en`. Use `--s3` with automatic language detection to follow the device’s text segmentation. Both paths run on the host and produce mono 24 kHz WAV files. Host timings do not predict hardware latency. Floating-point differences can change the output slightly across platforms.

The [host runner](host/main.cpp) also accepts whitespace-separated `id:stress` pairs on standard input, one clause per line with boundary and language markers. Supply the weight path and Mandarin and English speech rates from [voices.json](../voices.json). Output is raw 16-bit little-endian mono PCM. The runner uses AVX2 on compatible x86 CPUs and falls back to portable C.

## Reproduce the weights

```sh
python download.py E06 --precision fp32
python w8a8/export.py E06.safetensors build/E06.w8a8.bin
```

The exporter uses the 32 bilingual token sequences in [calibration.jsonl](calibration.jsonl) to calibrate 99 activation points. Compare its SHA-256 output with `w8a8_sha256` in [voices.json](../voices.json). Each voice requires separate calibration. The download script verifies the released weights before use.

[Source credits and changes](src/UPSTREAM.md) · [Upstream license](src/LICENSE)
