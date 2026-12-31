"""Synthesize one sentence or a batch with SPX TTS Mini."""

import argparse
import json
from pathlib import Path

import soundfile as sf
import torch

from .engine import VOICES, MiniTTS
from .threads import inference_threads


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--voice", choices=sorted(VOICES), default="E06")
    parser.add_argument("--lang", choices=["auto", "en", "zh"], default="auto")
    parser.add_argument("--device", choices=["cpu", "cuda"], default="cpu")
    parser.add_argument("--precision", choices=["fp32", "int8", "w8a8"], default="fp32")
    parser.add_argument(
        "--s3", action="store_true",
        help="Use S3 streaming text rules with the W8A8 host runner",
    )
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--text")
    inputs.add_argument(
        "--jsonl",
        type=Path,
        help="One object per line with text, out and optional lang",
    )
    parser.add_argument("--out", type=Path)
    parser.add_argument(
        "--short-web", action="store_true", help="Use the earlier compact URL readings"
    )
    parser.add_argument("--threads", type=int, help="CPU intra-op threads")
    args = parser.parse_args()
    if args.threads is not None and args.threads < 1:
        parser.error("--threads must be positive")
    if args.precision != "fp32" and args.device != "cpu":
        parser.error("INT8 and W8A8 run on CPU. Use --precision fp32 for CUDA.")
    if args.s3 and (args.precision != "w8a8" or args.lang != "auto" or args.short_web):
        parser.error("--s3 requires --precision w8a8, automatic language and default text rules")
    if args.jsonl:
        if args.out:
            parser.error("Set out on each JSONL row")
        rows = [
            json.loads(line)
            for line in args.jsonl.read_text(encoding="utf-8").splitlines()
            if line.strip()
        ]
    else:
        if not args.out:
            parser.error("Specify --out FILE.wav")
        rows = [dict(text=args.text, out=args.out)]
    torch.set_num_threads(args.threads or inference_threads(args.device, args.precision))
    with MiniTTS(args.voice, args.device, precision=args.precision, s3=args.s3) as tts:
        for row in rows:
            target = Path(row["out"])
            if target.suffix.lower() != ".wav":
                parser.error("Output must be a .wav file")
            if target.exists():
                raise FileExistsError(target)
            audio = tts.synth(
                row["text"], row.get("lang", args.lang), web=not args.short_web
            )
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open("xb") as fp:
                sf.write(fp, audio, tts.sample_rate, format="WAV", subtype="PCM_16")
            print(f"{args.voice}  {len(audio) / tts.sample_rate:.2f}s  {target}")


if __name__ == "__main__":
    main()
