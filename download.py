"""Fetch the shared SPX TTS Frontend Lite assets and selected SPX TTS Mini voice weights."""

import argparse
import json
import os
from pathlib import Path
from tempfile import NamedTemporaryFile

from huggingface_hub import hf_hub_download

ROOT = Path(__file__).resolve().parent
VOICES = json.loads((ROOT / "voices.json").read_text())

try:
    from spx_tts_frontend.download import ASSETS, REPO, matches
except ModuleNotFoundError as exc:
    if not exc.name.startswith("spx_tts_frontend"):
        raise
    raise SystemExit("Run git submodule update --init --recursive first") from exc


def fetch(target, digest):
    """Only install files matching this release's SHA-256, even if main moves."""
    if matches(target, digest):
        return
    source = Path(hf_hub_download(REPO, target.name))
    target.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=target.parent, delete=False) as f:
        tmp = Path(f.name)
    try:
        tmp.write_bytes(source.read_bytes())
        if not matches(tmp, digest):
            raise ValueError(f"Checksum mismatch for {target.name}")
        os.replace(tmp, target)
    finally:
        tmp.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "voice", choices=[*VOICES, "all", "frontend"], nargs="?", default="E06"
    )
    parser.add_argument(
        "--precision", choices=["fp32", "int8", "w8a8", "all", "both"], default="fp32",
        help="Use all for all three formats. The older both option still fetches FP32 and W8A8.",
    )
    args = parser.parse_args()
    selection = args.voice
    for path, digest in ASSETS.items():
        fetch(ROOT / "spx_tts_frontend" / path, digest)
        print("Verified", path)
    if selection == "frontend":
        return
    choices = {"all": ("fp32", "int8", "w8a8"), "both": ("fp32", "w8a8")}
    formats = choices.get(args.precision, (args.precision,))
    for voice in VOICES if selection == "all" else [selection]:
        for precision in formats:
            suffix = {"fp32": "", "int8": ".int8", "w8a8": ".w8a8"}[precision]
            ext = "bin" if precision == "w8a8" else "safetensors"
            key = "sha256" if precision == "fp32" else f"{precision}_sha256"
            filename = f"{voice}{suffix}.{ext}"
            fetch(ROOT / filename, VOICES[voice][key])
            print("Verified", filename)


if __name__ == "__main__":
    main()
