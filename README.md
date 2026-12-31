# SPX TTS Mini

SPX TTS Mini generates 24 kHz speech in Mandarin, English, or a mix of both. Each voice has **4.997M parameters**. Use **FP32** on CPU or CUDA, or **INT8** for a smaller CPU model.

[Benchmark results](#performance) · [Model weights on Hugging Face](https://huggingface.co/SurdAI/spx-tts-mini)

## Voices

| Voice | Style | Weights | FP32 sample |
|---|---|---|---|
| E01 | Male host | [FP32](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/E01.safetensors) · [INT8](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/E01.int8.safetensors) | [WAV](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/E01.wav) |
| K01 | Curious child character | [FP32](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/K01.safetensors) · [INT8](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/K01.int8.safetensors) | [WAV](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/K01.wav) |
| E06 | Female assistant | [FP32](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/E06.safetensors) · [INT8](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/E06.int8.safetensors) | [WAV](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/E06.wav) |
| TW02 | Taiwan Mandarin, female | [FP32](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/TW02.safetensors) · [INT8](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/TW02.int8.safetensors) | [WAV](https://huggingface.co/SurdAI/spx-tts-mini/resolve/main/TW02.wav) |

[Try more voices on SurdAI →](https://surdai.com/en/blog/spx-tts-preview)

## Quick start

Linux · Python 3.13 · CMake 3.16+ · C++17

Run from the repository root. The weights and frontend assets are public.

```bash
git submodule update --init --recursive
python -m pip install -r requirements.txt
python download.py E06 --precision int8
bash build.sh
read -r -p "Enter the text you want to hear > " text
python -m spx_tts --voice E06 --precision int8 --text "$text" --out speech.wav
```

FP32 is the default and supports `--device cuda`. To download all four voices in one format, run `python download.py all --precision fp32` or `python download.py all --precision int8`.

## Playground

[Try more voices](https://surdai.com/en/blog/spx-tts-preview) · [Playground source](examples/playground)

Choose a voice, adjust the speed, pitch and intonation, then listen or download a 24 kHz WAV. The static playground runs in your browser using WebAssembly and loads weights on demand. It starts with INT8 and shows download progress for the engine and voice. FP32 and INT8 stream by phrase. Text and audio stay on your device.

To run the Python version after setup, start the server and open [127.0.0.1:7863](http://127.0.0.1:7863/).

```bash
python examples/playground/server.py
```

To build the static version, activate Emscripten 3.1.74, install the esbuild CLI (tested with 0.25.12), and run the following from the repository root after setup.

```bash
python download.py all --precision all
bash examples/playground/build-web.sh
python -m http.server 8080 --bind 127.0.0.1 --directory build/playground
```

Open [127.0.0.1:8080](http://127.0.0.1:8080/) in a browser with WebAssembly SIMD support. For a private static Space, upload the contents of `build/playground` only. This directory includes the weights. Keep it out of the source repository.

## Listen locally

After setup, run [the local player](examples/listen.py) and open [127.0.0.1:7862](http://127.0.0.1:7862/). Choose a downloaded voice and format, then pick a passage or type your own text. On first use, both players open in Chinese with a Mandarin example if your browser prefers Chinese. Otherwise, they open in English with an English example. Choose **EN** or **中文** to switch languages. Each player remembers your choice and preserves your own text and playback.

```bash
python examples/listen.py
```

The [40 examples](examples/sentences.jsonl) include 12 longer Mandarin stories, everyday conversations, children's stories, announcements, mixed speech and English. Use the same file to generate all 40 WAVs in `samples/`.

```bash
python -m spx_tts --voice E06 --precision int8 --jsonl examples/sentences.jsonl
```

Rename the output folder before running another voice. The batch command stops if an output file already exists.

For AI assistants, the [SPX TTS Mini skill](skills/spx-tts-mini/SKILL.md) covers setup, voice selection, batch synthesis and WAV validation.

## Performance

SPX TTS Mini FP32 synthesized **4,956 sentences** across nine Open TTS datasets using one voice (E06). On a single NVIDIA H200, Mandarin speech reached **183.83× real time** at **0.98% character error rate (CER)**. English speech reached **299.45× real time** at **0.83% word error rate (WER)** and scored **4.225 UTMOS**.

RTFx measures seconds of audio generated per second. UTMOS estimates naturalness automatically. This run measured UTMOS only for English. Higher RTFx and UTMOS are better. Lower CER and WER are better. Each dataset has equal weight in its language’s error rate. The evaluation sets were also used during tuning. These are our measurements submitted for leaderboard review.

<details>
<summary>H200 · CER, WER, real-time speed and English UTMOS by dataset</summary>

[Hugging Face Jobs, December 30, 2026](https://github.com/huggingface/open-tts-leaderboard/pull/128). One H200 per job, batch size 1, two untimed warm-ups. The run predates the Mandarin year-range fix and runtime optimizations.

**SPX TTS Mini FP32 · H200 · Mandarin**

| Dataset | Sentences | CER ↓ | RTFx ↑ |
|---|---:|---:|---:|
| Seed-TTS | 2,020 | 0.75% | 174.17× |
| CV3-Eval | 500 | 1.37% | 204.18× |
| MiniMax | 100 | 0.17% | 188.04× |
| ZTTS2-Mini-clean | 95 | 1.63% | 254.43× |
| **Overall** | **2,715** | **0.98%** | **183.83×** |

**SPX TTS Mini FP32 · H200 · English**

| Dataset | Sentences | WER ↓ | RTFx ↑ | UTMOS ↑ |
|---|---:|---:|---:|---:|
| Seed-TTS | 1,088 | 0.72% | 284.77× | 4.240 |
| CV3-Eval | 500 | 0.96% | 352.81× | 4.221 |
| MiniMax | 100 | 0.16% | 385.97× | 4.239 |
| ZTTS2-Mini-clean | 53 | 0.58% | 444.84× | 4.192 |
| Gradium-hard | 500 | 1.75% | 231.53× | 4.234 |
| **Overall** | **2,241** | **0.83%** | **299.45×** | **4.225** |

[H200 results (CSV)](https://surdai.com/static/blog/spx-tts-mini/h200.csv)

</details>

<details>
<summary>Local CPU · CER, WER, real-time speed and English UTMOS by dataset</summary>

The December 28 CPU run used the same FP32 voice for all nine datasets. Each language’s overall speed is total audio duration divided by total generation time.

**SPX TTS Mini FP32 · CPU · Mandarin**

| Dataset | Sentences | CER ↓ | RTFx ↑ |
|---|---:|---:|---:|
| Seed-TTS | 2,020 | 0.75% | 52.99× |
| CV3-Eval | 500 | 1.35% | 44.79× |
| MiniMax | 100 | 0.17% | 35.82× |
| ZTTS2-Mini-clean | 95 | 1.66% | 53.97× |
| **Overall** | **2,715** | **0.98%** | **49.98×** |

**SPX TTS Mini FP32 · CPU · English**

| Dataset | Sentences | WER ↓ | RTFx ↑ | UTMOS ↑ |
|---|---:|---:|---:|---:|
| Seed-TTS | 1,088 | 0.70% | 51.82× | 4.240 |
| CV3-Eval | 500 | 0.92% | 47.15× | 4.220 |
| MiniMax | 100 | 0.16% | 58.25× | 4.239 |
| ZTTS2-Mini-clean | 53 | 0.58% | 48.89× | 4.195 |
| Gradium-hard | 500 | 1.68% | 62.45× | 4.236 |
| **Overall** | **2,241** | **0.81%** | **52.14×** | **4.226** |

[CPU results and timings (CSV)](https://surdai.com/static/blog/spx-tts-mini/scores.csv)

A separate CPU check with the updated runtime and unchanged weights scored 0.97% Mandarin CER, 0.82% English WER and 4.225 English UTMOS. The speeds above apply only to the December 28 run.

</details>

<details>
<summary>Time to first audio · A100 and CPU · P50, P90 and P95</summary>

| Hardware | P50 | P90 | P95 | RTFx ↑ |
|---|---:|---:|---:|---:|
| A100 Large | 22.92 ms | 30.67 ms | 35.95 ms | 256.09× |
| CPU Upgrade · 8 threads | 36.99 ms | 70.71 ms | 82.68 ms | 141.51× |

The optimized FP32 runtime returns a full waveform. Each device processed 500 CV3-Eval English utterances at batch size 1. Timing excludes model loading and the first three requests. Each timing distribution covers 497 measured requests. Because the runtime returns the whole waveform, this latency includes synthesis of the full sentence.

</details>

[Interactive benchmarks and on-device tests](https://surdai.com/en/blog/spx-tts-mini#leaderboard) · [中文评测](https://surdai.com/zh/blog/spx-tts-mini#leaderboard)

### FP32 vs. INT8

We tested both formats locally on December 27, 2026 using the same E06 voice and runtime. These results are separate from the HF Jobs run above.

| SPX TTS Mini · E06 | Size per voice | Mandarin CER ↓ | English WER ↓ |
|---|---:|---:|---:|
| FP32 | 20 MB | 0.98% | 0.81% |
| INT8 | 5 MB | 0.98% | 0.86% |

INT8 reduces the checkpoint from 20 MB to 5 MB per voice. Mandarin CER stays at 0.98% after rounding. English WER increases by 0.05 percentage points.

![Mandarin CER across four datasets. SPX TTS Mini FP32 and INT8 both score 0.98% locally.](docs/benchmark-zh.png)

![English WER across five datasets. SPX TTS Mini scores 0.81% in FP32 and 0.86% in INT8 locally.](docs/benchmark-en.png)

The numbered rows follow the [Open TTS Leaderboard](https://huggingface.co/spaces/hf-audio/open_tts_leaderboard) on December 27, 2026. Each dataset has equal weight.

<details>
<summary>Top 15 by language · model size, CER, WER, H200 speed and English UTMOS</summary>

Dashes mark metrics unavailable for the earlier local runs. See the H200 table above for SPX TTS Mini’s separate GPU results.

Parameter counts use the [leaderboard’s Size (B) field](https://huggingface.co/spaces/hf-audio/open_tts_leaderboard/blob/main/leaderboard_views.py). Counts may be rounded and can differ from model names. E06 counts acoustic parameters per voice. Sizes are checkpoint files in decimal MB, rounded to the nearest MB.

**Mandarin · 4 datasets**

| Rank | Model | Params | Size (MB) | CER ↓ | H200 RTFx ↑ |
|---:|---|---:|---:|---:|---:|
| Local | **SPX TTS Mini · FP32** | 4.997M | 20 | 0.98% | — |
| Local | **SPX TTS Mini · INT8** | 4.997M | 5 | 0.98% | — |
| 1 | [k2-fsa/OmniVoice](https://huggingface.co/k2-fsa/OmniVoice) | 810M | 3,256 | 1.08% | 44.76× |
| 2 | [FunAudioLLM/Fun-CosyVoice3-0.5B-2512 (RL)](https://huggingface.co/FunAudioLLM/Fun-CosyVoice3-0.5B-2512) | 110M | 4,435 | 1.18% | 2.76× |
| 3 | [OpenMOSS-Team/MOSS-TTS](https://huggingface.co/OpenMOSS-Team/MOSS-TTS) | 8.49B | 16,980 | 1.43% | 24.51× |
| 4 | [Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice](https://huggingface.co/Qwen/Qwen3-TTS-12Hz-1.7B-CustomVoice) | 1.92B | 4,516 | 1.46% | 12.49× |
| 5 | [IndexTeam/IndexTTS-2.5](https://huggingface.co/IndexTeam/IndexTTS-2.5) | 1.67B | 5,474 | 1.64% | 2.35× |
| 6 | [tencent/AuK](https://huggingface.co/tencent/AuK) | 1.53B | 6,760 | 1.68% | 5.40× |
| 7 | [inclusionAI/Ming-3.0-tts-0.5B](https://huggingface.co/inclusionAI/Ming-3.0-tts-0.5B) | 1.48B | 2,987 | 1.68% | 1.16× |
| 8 | [neuphonic/neutts-mini-1](https://huggingface.co/neuphonic/neutts-mini-1) | 47M | 79 | 1.69% | 18.80× |
| 9 | [Edge0/Audio8-TTS-Realistic-0.6b](https://huggingface.co/Edge0/Audio8-TTS-Realistic-0.6b) | 940M | 2,552 | 1.69% | 11.65× |
| 10 | [bgub/pokka (Mini)](https://huggingface.co/bgub/pokka) | 120M | 151 | 1.75% | 148.20× |
| 11 | [bosonai/higgs-tts-3-4b](https://huggingface.co/bosonai/higgs-tts-3-4b) | 4.65B | 9,310 | 1.82% | 73.08× |
| 12 | [BreezeBlue/Breeze-TTS-2](https://huggingface.co/BreezeBlue/Breeze-TTS-2) | 3.47B | 7,649 | 1.83% | 3.33× |
| 13 | [openbmb/VoxCPM2](https://huggingface.co/openbmb/VoxCPM2) | 2.38B | 4,957 | 1.84% | 1.78× |
| 14 | [bgub/pokka](https://huggingface.co/bgub/pokka) | 421M | 487 | 1.87% | 65.62× |
| 15 | [Zyphra/ZONOS3-Mini](https://huggingface.co/Zyphra/ZONOS3-Mini) | 800M | 9,733 | 1.99% | 62.40× |

**English · 5 datasets**

| Rank | Model | Params | Size (MB) | WER ↓ | H200 RTFx ↑ | UTMOS ↑ |
|---:|---|---:|---:|---:|---:|---:|
| Local | **SPX TTS Mini · FP32** | 4.997M | 20 | 0.81% | — | — |
| Local | **SPX TTS Mini · INT8** | 4.997M | 5 | 0.86% | — | — |
| 1 | [neuphonic/neutts-mini-1](https://huggingface.co/neuphonic/neutts-mini-1) | 47M | 79 | 1.07% | 19.08× | 4.4 |
| 2 | [oddadmix/tiny-voca-english](https://huggingface.co/oddadmix/tiny-voca-english) | 4.5M | 21 | 1.10% | 54.19× | 4.55 |
| 3 | [oddadmix/micro-voca-english](https://huggingface.co/oddadmix/micro-voca-english) | 2.3M | 12 | 1.11% | 65.48× | 4.53 |
| 4 | [bgub/pokka](https://huggingface.co/bgub/pokka) | 421M | 487 | 1.44% | 57.54× | 4.35 |
| 5 | [bgub/pokka (Mini)](https://huggingface.co/bgub/pokka) | 120M | 151 | 1.50% | 132.05× | 4.15 |
| 6 | [software-mansion/Reverb-TTS](https://huggingface.co/software-mansion/Reverb-TTS) | 297M | 594 | 1.59% | 200.23× | 4.46 |
| 7 | [N0t-Harshil/BHOLE](https://huggingface.co/N0t-Harshil/BHOLE) | 5.8M | 25 | 1.61% | 25.87× | 4.44 |
| 8 | [gradium/phonon-31m-en](https://huggingface.co/gradium/phonon-31m-en) | 41.1M | 103 | 1.66% | 4.70× | 4.45 |
| 9 | [gradium/phonon-13.3m-en](https://huggingface.co/gradium/phonon-13.3m-en) | 16M | 40 | 1.66% | 7.44× | 4.47 |
| 10 | [ConwayResearch/Underdog-Woof](https://huggingface.co/ConwayResearch/Underdog-Woof) | 38M | 41 | 1.67% | 13.47× | 4.45 |
| 11 | [gradium/phonon-40m-en](https://huggingface.co/gradium/phonon-40m-en) | 50.5M | 122 | 1.75% | 4.28× | 4.45 |
| 12 | [hexgrad/Kokoro-82M](https://huggingface.co/hexgrad/Kokoro-82M) | 80M | 327 | 1.84% | 73.29× | 4.51 |
| 13 | [sahilmahendrakar/Paradee-8M-v1.3](https://huggingface.co/sahilmahendrakar/Paradee-8M-v1.3) | 8M | 8 | 1.93% | 49.43× | 4.38 |
| 14 | [gradium/phonon-6.8m-en](https://huggingface.co/gradium/phonon-6.8m-en) | 9.5M | 26 | 1.95% | 7.87× | 4.46 |
| 15 | [maya-research/maya2-native](https://huggingface.co/maya-research/maya2-native) | 2.03B | 5,005 | 2.12% | 99.48× | 4.13 |

**Additional models near E06 in parameter count**

We selected the four nearest entries by reported parameter count in each language. Two in each group already appear above. The remaining entries are below.

| Language | Rank | Model | Params | Size (MB) | Error ↓ |
|---|---:|---|---:|---:|---:|
| Mandarin | 17 | [hexgrad/Kokoro-82M](https://huggingface.co/hexgrad/Kokoro-82M) | 80M | 327 | 2.33% CER |
| Mandarin | 19 | [TEQUILA123/suxin-light](https://huggingface.co/TEQUILA123/suxin-light) | 28.6M | 88 | 2.75% CER |
| English | 17 | [n4ze3m/tiny-voca (M2)](https://huggingface.co/n4ze3m/tiny-voca) | 4.5M | 18 | 2.20% WER |
| English | 18 | [n4ze3m/tiny-voca (F2)](https://huggingface.co/n4ze3m/tiny-voca) | 4.5M | 18 | 2.23% WER |


</details>

<details>
<summary>Checkpoint size and errors by dataset</summary>

INT8 uses dynamic quantization for 20 acoustic layers on CPU. The INT8 checkpoint is smaller than 23 of 23 Mandarin and 55 of 57 English checkpoints in this snapshot. Shared frontend assets add about 3 MB once. File sizes exclude working memory.

| Language | Dataset | Utterances | FP32 | INT8 |
|---|---|---:|---:|---:|
| Mandarin | Seed-TTS | 2,020 | 0.75% | 0.76% |
| Mandarin | CV3-Eval | 500 | 1.35% | 1.37% |
| Mandarin | MiniMax | 100 | 0.17% | 0.17% |
| Mandarin | ZTTS2-Mini-clean | 95 | 1.66% | 1.63% |
| English | Seed-TTS | 1,088 | 0.70% | 0.71% |
| English | CV3-Eval | 500 | 0.95% | 0.98% |
| English | MiniMax | 100 | 0.16% | 0.16% |
| English | ZTTS2-Mini-clean | 53 | 0.50% | 0.74% |
| English | Gradium-hard | 500 | 1.78% | 1.71% |

Mandarin uses character error rate (CER) and English uses word error rate (WER). We calculate the means before rounding.

</details>

<details>
<summary>FP32 speech quality, CPU speed and results by dataset</summary>

E06 uses SPX TTS Frontend Lite in both languages.

We also rescored the same audio at three ASR batch sizes. Each column is the unweighted mean of the dataset error rates. The audio and scoring rules stayed fixed.

| ASR batch size | Mandarin CER · 4 sets | English WER · 5 sets | English WER · 4 sets |
|---:|---:|---:|---:|
| 32 | 0.9817% | 0.8149% | 0.5745% |
| 16 | 0.9790% | 0.8117% | 0.5938% |
| 8 | 0.9938% | 0.8179% | 0.5938% |

Batch size only tests recognition variability on the same audio. On a separate check of 689 Mandarin–English sentence pairs from [FLORES-101](https://github.com/facebookresearch/flores/blob/main/flores200/README.md), Mandarin CER rose from 3.07% to 3.12% and English WER fell from 1.17% to 1.14% versus the preceding version of SPX TTS Frontend Lite. We used the dev split and removed pairs overlapping earlier evaluations. These figures are separate from the Open TTS comparison.

### Mandarin

Character error rate (%) across 2,715 utterances. Lower is better.

| Model | Seed-TTS | CV3 | MiniMax | ZTTS2 | Mean CER ↓ |
|---|---:|---:|---:|---:|---:|
| SPX TTS Mini · E06 · SPX TTS Frontend Lite | 0.75 | 1.35 | 0.17 | 1.66 | 0.98 |
| E06 · previous hybrid frontend | 0.74 | 1.36 | 0.24 | 1.90 | 1.06 |
| OmniVoice | 0.57 | 1.29 | 0.28 | 2.19 | 1.08 |
| Fun-CosyVoice3 0.5B (RL) | 0.50 | 1.48 | 0.24 | 2.48 | 1.18 |

Both languages use one E06 checkpoint and the same SPX TTS Frontend Lite build. Mini resolves sentence-level context in Python, then SPX TTS Frontend Lite normalizes the text and generates phonemes in C++17. No external G2P or segmentation package is required. The acoustic weights are unchanged.

### Mandarin naturalness and voice similarity

These historical measurements used the previous frontend. We synthesized the same 40 Mandarin sentences per voice, sampling 10 from each of the four sets above. UTMOS22 is an automatic proxy for naturalness, not a listening test. Scores can be sensitive to language and speaking style. Compare them within this Mandarin sample only.

| Voice | Predicted MOS ↑ | Same voice ↑ | Other voices ↓ |
|---|---:|---:|---:|
| E01 | 3.38 | 0.892 | 0.189 |
| K01 | 2.07 | 0.929 | 0.184 |
| E06 | 3.16 | 0.905 | 0.349 |
| TW02 | 3.07 | 0.920 | 0.253 |

Similarity is mean cosine similarity between [CAMPPlus](https://modelscope.cn/models/iic/CosyVoice-300M) speaker embeddings of different sentences. Each voice has 780 within-voice pairs and 4,680 pairs against the other three voices. This measures consistency across synthesized speech. It does not measure fidelity to a human reference.

### English

Word error rate (%) across 2,241 utterances. The four-set mean uses Seed-TTS, CV3, MiniMax and ZTTS2. The five-set mean adds Gradium-hard. UTMOS is a predicted quality score across all five sets.

| Model | Four-set WER ↓ | Gradium-hard WER ↓ | Five-set WER ↓ | UTMOS ↑ |
|---|---:|---:|---:|---:|
| SPX TTS Mini · E06 · SPX TTS Frontend Lite | 0.57 | 1.78 | 0.81 | 4.23 |
| E06 · previous hybrid frontend | 0.70 | 2.40 | 1.04 | 4.24 |
| [tiny-voca-english](https://huggingface.co/oddadmix/tiny-voca-english) | 0.62 | 3.02 | 1.10 | 4.55 |
| Neutts-mini-1 | 0.72 | 2.46 | 1.07 | 4.40 |
| Kokoro-82M | 0.64 | 6.64 | 1.84 | 4.51 |

#### E06 results by dataset

| Dataset | Utterances | WER ↓ | UTMOS ↑ |
|---|---:|---:|---:|
| Seed-TTS | 1,088 | 0.70% | 4.24 |
| CV3-Eval | 500 | 0.95% | 4.22 |
| MiniMax | 100 | 0.16% | 4.24 |
| ZTTS2-Mini-clean | 53 | 0.50% | 4.19 |
| Gradium-hard | 500 | 1.78% | 4.24 |

The same English speaking rate was used for all five datasets. SPX TTS Frontend Lite uses neighboring words to distinguish unstressed prepositions from digits. Mini also separates time ranges, dates, phone numbers and filenames before splitting the text into sentences.

### CPU synthesis

Intel Core i9-14900K, Linux, PyTorch 2.10, one PyTorch thread. Each run synthesizes the three sentences in the Mandarin samples. Times are medians of 11 warm runs per voice, including text processing and waveform generation. Model loading, file writes and the gaps added between clips are excluded.

| Voice | Audio | Synthesis | Speed vs. real time ↑ |
|---|---:|---:|---:|
| E01 | 12.59 s | 179 ms | 70.5× |
| K01 | 13.27 s | 188 ms | 70.6× |
| E06 | 12.38 s | 179 ms | 69.3× |
| TW02 | 13.54 s | 198 ms | 68.5× |

</details>

## SPX TTS Frontend Lite

[SPX TTS Frontend Lite](https://github.com/Surd-AI-Research/spx-tts-frontend-lite) handles Mandarin and English text in C++17. It matched SPX TTS Frontend on all 12,130 text normalization examples.

![Accuracy of SPX TTS Frontend, SPX TTS Frontend Lite and the best external tool on each of four tasks](docs/frontend-comparison.png)

<details>
<summary>Frontend benchmarks and scoring methods</summary>

We ran each tool separately. SPX TTS Mini uses only SPX TTS Frontend Lite for pronunciation.

### Mandarin polyphones

Only the marked character is scored. Both the syllable and tone must match. We normalize spelling variants of ü and neutral tone. Each dataset has equal weight in the mean. CVTE and CPP overlap, so 20,747 records represent 11,812 distinct sentence and position pairs.

| Frontend or tool | Mean | CVTE (8,935) | CVTEh (376) | CPP (10,254) | SemiPPL (1,182) |
|---|---:|---:|---:|---:|---:|
| SPX TTS Frontend | **97.23%** | **99.04%** | **97.07%** | **98.73%** | **94.08%** |
| SPX TTS Frontend Lite | 96.55% | 98.98% | 94.95% | 98.68% | 93.57% |
| pypinyin + large_pinyin | 86.75% | 89.22% | 92.02% | 89.86% | 75.89% |
| cppinyin | 83.35% | 89.24% | 83.78% | 89.91% | 70.47% |
| cpp-pinyin | 80.73% | 90.15% | 65.69% | 90.59% | 76.48% |
| g2pW | 78.84% | 86.10% | 49.73% | 86.14% | 93.40% |
| pypinyin | 78.16% | 86.92% | 67.29% | 87.87% | 70.56% |
| g2pM | 67.97% | 96.56% | 24.20% | 97.31% | 53.81% |
| xpinyin | 55.65% | 77.27% | 20.21% | 78.40% | 46.70% |

The two SPX frontends differ on 28 records. SPX TTS Frontend matches 26 of those references and SPX TTS Frontend Lite matches two. The largest gap is on CVTEh, with 365 versus 357 correct out of 376. g2pW uses the packaged model with simplified Chinese conversion. xpinyin is a single-character lookup baseline.

### Text normalization

A sentence counts as correct if it matches any reference after standardizing case, spacing, typographic apostrophes and common final punctuation. We also normalize common Chinese punctuation forms. Other valid phrasings can score as errors. The main tables use a specified language. Each mean weights datasets equally.

**Mandarin**

| Frontend or tool | Mean | PolyNorm (540) | WeText (157) | NeMo (367) |
|---|---:|---:|---:|---:|
| SPX TTS Frontend | **84.32%** | **79.07%** | 79.62% | 94.28% |
| SPX TTS Frontend Lite | **84.32%** | **79.07%** | 79.62% | 94.28% |
| WeTextProcessing | 78.33% | 53.33% | **97.45%** | 84.20% |
| LingTTS SDK | 73.32% | 52.22% | 85.99% | 81.74% |
| NeMo Text Processing | 62.01% | 38.89% | 47.13% | **100.00%** |
| WeText | 61.57% | 52.78% | 79.62% | 52.32% |

**English**

| Frontend or tool | Mean | PolyNorm (540) | WeText (131) | NeMo (496) | Proteno (9,899) |
|---|---:|---:|---:|---:|---:|
| SPX TTS Frontend | **69.50%** | **79.26%** | 68.70% | 78.83% | **51.22%** |
| SPX TTS Frontend Lite | **69.50%** | **79.26%** | 68.70% | 78.83% | **51.22%** |
| NeMo Text Processing | 59.96% | 33.33% | 73.28% | **98.99%** | 34.24% |
| WeTextProcessing | 58.19% | 32.78% | **94.66%** | 73.59% | 31.74% |
| WeText | 50.23% | 29.63% | 77.86% | 60.48% | 32.95% |
| g2p-en (numbers only) | 23.52% | 12.78% | 32.06% | 25.00% | 24.23% |

Both SPX frontends produced identical strings on all 12,130 inputs in each mode. Switching the standalone normalizer to automatic language detection changes the Mandarin mean from **84.32% to 82.50%** and the English mean from **69.50% to 53.75%**. For known languages use `--normalize-zh` or `--normalize-en`. The WeText and NeMo sets may favor their own conventions. LingTTS SDK is an additional offline reference. WeText and WeTextProcessing are separate implementations.

### English pronunciation

On 6,235 CMUdict test words, both SPX frontends matched 4,315 references with stress and 4,582 without stress. Phone error rate uses stress-aware edit distance to the closest reference. Lower is better for that column.

| Frontend or tool | With stress | Without stress | Phone error rate ↓ |
|---|---:|---:|---:|
| SPX TTS Frontend | **69.21%** | **73.49%** | **7.59%** |
| SPX TTS Frontend Lite | **69.21%** | **73.49%** | **7.59%** |
| g2p-en | 68.89% | 72.21% | 9.62% |
| Dizione | 68.08% | 72.57% | 7.82% |
| Misaki + eSpeak NG | 45.04% | 53.22% | 15.31% |
| eSpeak NG | 34.58% | 41.72% | 20.64% |

Both SPX frontends use a fixed training-root lexicon in this test. g2p-en and Dizione use their spelling models. Misaki excludes direct test-word lookup and uses eSpeak NG as a fallback. Standalone eSpeak NG uses its US English defaults. We mapped all outputs to a common phone inventory. Differences in stress, accent, lexicon access and training overlap affect this comparison.

### Resource size and CPU time

| Frontend | Mandarin model | All five assets | 20,747 polyphones | 12,130 normalizations |
|---|---:|---:|---:|---:|
| SPX TTS Frontend | 569,118 B | 3,212,301 B | 841.60 ms | **145.67 ms** |
| SPX TTS Frontend Lite | **483,214 B** | **3,126,397 B** | **575.86 ms** | 146.39 ms |

Only the Mandarin model changed in size. The other four files have identical hashes. The five files exclude the executable and acoustic weights. Timings are batch medians from nine alternating runs on one logical core of an Intel Core i9-14900K after warm-up, including process startup. Normalization used automatic language detection. The small normalization timing difference falls within run-to-run variation.

</details>

SPX TTS Mini draws on [Tiny Voca](https://github.com/n4ze3m/tiny-voca).

## Citation

If you use SPX TTS Mini in your research, please cite the project.

```bibtex
@misc{surdai2026spxttsmini,
  author = {{SurdAI}},
  title  = {{SPX TTS Mini}: Bilingual Text-to-Speech for Mandarin and English},
  year   = {2026},
  url    = {https://github.com/Surd-AI-Research/spx-tts-mini}
}
```

## License and commercial inquiries

SurdAI’s contributions to SPX TTS Mini and SPX TTS Frontend Lite, along with the voice weights it licenses, are available under the [PolyForm Noncommercial License 1.0.0](LICENSE). Third-party materials and separately licensed files retain their [own terms](NOTICE).

For commercial licensing and partnerships, email [contact@surdai.com](mailto:contact@surdai.com).

© 2026 [SurdAI](https://surdai.com/en/blog/spx-tts-preview). All rights reserved.
