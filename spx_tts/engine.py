"""One acoustic network per session with a shared bilingual front end."""

import hashlib
import json
import re
import subprocess
import threading
from pathlib import Path

import numpy as np
import torch
from safetensors.torch import load_file

from . import english, mandarin
from .frontend import Frontend
from .tiny_voca import infer
from .tiny_voca import Config, TinyVoca


ROOT = Path(__file__).resolve().parent.parent
VOICES = json.loads((ROOT / "voices.json").read_text())


def _language(text):
    if english.CJK.search(text) or not re.search("[A-Za-z]", text):
        return "zh"
    return "en"


def _load_int8(model, tensors):
    """Use dynamic INT8 for acoustic linear layers and unpack the other groups."""
    from torch.ao.nn.quantized.dynamic import Linear

    if torch.backends.quantized.engine == "none":
        raise RuntimeError("INT8 requires a PyTorch CPU quantization backend")

    layers = {}
    for key, codes in list(tensors.items()):
        if codes.dtype != torch.int8:
            continue
        scale = tensors.pop(key + ".scale").float()
        name = key.removesuffix(".weight")
        layer = model.get_submodule(name)
        if name.startswith("acoustic_stack.") and isinstance(layer, torch.nn.Linear):
            weights = codes.float() * scale[:, None]
            quantized = torch.quantize_per_channel(
                weights,
                scale,
                torch.zeros_like(scale, dtype=torch.long),
                0,
                torch.qint8,
            )
            packed = Linear(
                layer.in_features, layer.out_features, layer.bias is not None
            )
            packed.set_weight_bias(quantized, tensors.get(name + ".bias"))
            layers[name] = packed
        else:
            # The last block of 64 can be short.
            factors = scale.repeat_interleave(64)[: codes.numel()]
            weights = codes.float() * factors.view_as(codes)
        tensors[key] = weights
    model.load_state_dict(tensors, strict=True)
    for name, layer in layers.items():
        model.set_submodule(name, layer)


class MiniTTS:
    """One bilingual voice per session. INT8 uses PyTorch and W8A8 uses the C runner."""

    sample_rate = 24000

    def __init__(self, voice="E06", device="cpu", *, precision="fp32", s3=False):
        if voice not in VOICES:
            raise ValueError(f"Unknown voice {voice!r}")
        if precision not in ("fp32", "int8", "w8a8"):
            raise ValueError("Expected precision='fp32', 'int8' or 'w8a8'")
        if precision != "fp32" and torch.device(device).type != "cpu":
            raise ValueError("INT8 and W8A8 run on CPU. Use FP32 for CUDA.")
        if s3 and precision != "w8a8":
            raise ValueError("The S3 simulation requires W8A8")
        self.s3 = s3
        self.voice = voice
        self.precision = precision
        self.speeds = VOICES[voice].copy()
        suffix, digest_key = {
            "fp32": (".safetensors", "sha256"),
            "int8": (".int8.safetensors", "int8_sha256"),
            "w8a8": (".w8a8.bin", "w8a8_sha256"),
        }[precision]
        p = ROOT / f"{voice}{suffix}"
        if not p.is_file():
            raise FileNotFoundError(
                f"Run python download.py {voice} --precision {precision} first"
            )
        digest = self.speeds[digest_key]
        if hashlib.sha256(p.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Incorrect checksum for {p.name}")
        if precision == "w8a8":
            exe = ROOT / "build/spx-w8a8"
            if not exe.is_file():
                raise RuntimeError("Run bash build.sh first")
            self.command = [exe, p]
        else:
            cfg = Config.from_dict(json.loads((ROOT / "config.json").read_text()))
            self.model = TinyVoca(cfg)
            if precision == "int8":
                _load_int8(self.model, load_file(p))
            else:
                self.model.load_state_dict(load_file(p), strict=True)
                self.model.to(device)
            self.model.eval()
        self.lock = threading.Lock()
        self.front = Frontend(ROOT / "spx_tts_frontend")

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        with self.lock:
            if self.front is not None:
                self.front.close()
            self.front = None

    def prepare(self, text, lang="auto", web=True):
        if not isinstance(text, str) or not text.strip():
            raise ValueError("Empty text")
        text = " ".join(text.splitlines()).strip()
        if lang == "auto":
            lang = _language(text)
        if lang == "zh":
            speed = self.speeds["zh"]
            if len(text) > 22:
                speed = 0.90 if len(text) <= 44 and self.voice == "E06" else 0.86
            return mandarin.prepare(text), speed
        if lang != "en":
            raise ValueError("Expected auto, zh or en")
        return english.prepare(text, self.front.normalize, web), self.speeds["en"]

    @torch.inference_mode()
    def synth(self, text, lang="auto", web=True):
        with self.lock:
            if self.front is None:
                raise RuntimeError("Session is closed")
            if self.precision == "w8a8":
                if self.s3:
                    if lang != "auto" or not web:
                        raise ValueError("S3 mode uses automatic language detection and device text rules")
                    if not isinstance(text, str) or not text.strip():
                        raise ValueError("Empty text")
                    data = self.front.stream_phones(text)
                    zh, en = self.speeds["zh"], self.speeds["en"]
                else:
                    normalized, speed = self.prepare(text, lang, web)
                    phones = self.front.phones(normalized)
                    pairs = zip(phones.ids, phones.stress, strict=True)
                    data = (" ".join(f"{i}:{s}" for i, s in pairs) + "\n").encode("ascii")
                    zh = en = speed
                proc = subprocess.run(
                    [*self.command, str(zh), str(en)], input=data, capture_output=True
                )
                if proc.returncode:
                    raise RuntimeError(proc.stderr.decode(errors="replace").strip() or "W8A8 failed")
                pcm = np.frombuffer(proc.stdout, dtype="<i2")
                if not pcm.any():
                    raise ValueError("Empty W8A8 waveform")
                # Keep the device backend's raw PCM scale and phase.
                return pcm.astype(np.float32) / 32768
            if lang == "auto" and isinstance(text, str):
                lang = _language(text)
            text, speed = self.prepare(text, lang, web)
            y = (
                infer.speak_text(
                    self.model,
                    text,
                    "default",
                    speed=speed,
                    # Slightly narrow the Mandarin contour around the voiced mean.
                    pitch_range=0.95 if self.voice == "E06" and lang == "zh" else 1.0,
                    phonemize=self.front.phones,
                )[0]
                .cpu()
                .numpy()
                .reshape(-1)
            )
            if not y.size or not np.isfinite(y).all() or np.max(abs(y)) <= 0.001:
                raise ValueError("Invalid waveform")
            return y * min(0.91 / np.max(abs(y)), 0.082 / np.sqrt(np.mean(y * y)))
