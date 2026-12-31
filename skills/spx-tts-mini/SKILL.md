---
name: spx-tts-mini
description: Synthesize Mandarin, English, or mixed-language speech locally with SurdAI SPX TTS Mini. Use for voice auditions, bilingual text-to-speech, batch WAV generation, or running the local listening demo with downloaded voices.
---

# SPX TTS Mini

Run commands from a [SPX TTS Mini checkout](https://github.com/Surd-AI-Research/spx-tts-mini) containing `voices.json`, `download.py` and `spx_tts/`. In a bundled copy of this skill the checkout is two directories above this file. If the skill was installed separately, locate the user's checkout or clone the repository with its submodule when needed.

## Choose a voice and format

| Voice | Character |
| --- | --- |
| E06 | Female assistant |
| K01 | Child character |
| E01 | Male host |
| TW02 | Female, Taiwan Mandarin |

Honor the requested voice and precision. For a first CPU audition use E06 with INT8. FP32 supports CPU and CUDA. INT8 and W8A8 use CPU. The optional `--s3` flag applies device text rules to CPU W8A8 inference. It does not connect to hardware.

## Prepare the local runtime

Reuse a working installation when possible. For a fresh setup use an isolated Python 3.13 environment on Linux with CMake and a C++17 compiler. Substitute the chosen voice and precision below. The download command verifies the matching voice weights and SPX TTS Frontend Lite assets from [Hugging Face](https://huggingface.co/SurdAI/spx-tts-mini).

```bash
git submodule update --init --recursive
python -m pip install -r requirements.txt
python download.py E06 --precision int8
bash build.sh
```

For private downloads, use the user's existing authenticated session. If access is missing, have the user sign in locally with `hf auth login`. Never put a token in a prompt, script or output file.

## Generate speech

Preserve the text, punctuation, dates and names as supplied. Leave language detection on auto for mixed speech. Use a fresh output path. The CLI refuses to overwrite a WAV.

```bash
python -m spx_tts --voice E06 --precision int8 --text '明天的 design review 改到下午三点。' --out speech.wav
```

When passing arbitrary user text programmatically, pass it as a single argument in a subprocess argument list or encode it as JSON. For multiple utterances, create a UTF-8 JSONL file with one object per line, each with `text` and a unique `out` ending in `.wav`. Paths are relative to the working directory. Keep output paths within the chosen output folder. For voice comparisons use separate folders per voice. Split overlong passages at natural sentence boundaries.

```bash
python -m spx_tts --voice E06 --precision int8 --jsonl examples/sentences.jsonl
```

This example generates the full set under `samples/`. For interactive listening, run `python examples/listen.py` and use the printed loopback URL. Pass `--port` with an unused port if necessary. The player starts with a Mandarin example for Chinese browser locales and an English example otherwise. Use `?lang=en` or `?lang=zh` to open a specific language. Switching languages preserves user-entered text.

## Verify and deliver

Check that each file is a readable 24 kHz mono PCM16 WAV with non-silent samples. Return the file links, voice, format and duration. Describe listening or transcription checks only if performed. For the single-file example, verify with

```python
import numpy as np
import soundfile as sf

audio, rate = sf.read("speech.wav")
assert rate == 24000 and audio.ndim == 1 and audio.size
assert sf.info("speech.wav").subtype == "PCM_16"
assert np.isfinite(audio).all() and np.max(np.abs(audio)) > 0.001
print(f"{audio.size / rate:.2f} s")
```

For distribution or commercial use, refer to the checkout's `LICENSE` and `NOTICE` and the commercial contact in `README.md`. More voices are available on [SurdAI](https://surdai.com/en/blog/spx-tts-preview).
