"""24 kHz mono s16le output from SPX TTS Mini on the local CPU."""

from functools import lru_cache
from io import BytesIO
import math
from pathlib import Path
import select
import subprocess
import sys

import numpy as np
import soundfile as sf
import torch

PACKAGE = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PACKAGE))
from spx_tts import MiniTTS
from spx_tts.engine import VOICES, _language
from spx_tts.tiny_voca import infer
from spx_tts.tiny_voca.model import UtteranceTooLong
from spx_tts.tiny_voca.text import NothingToPronounce

torch.set_num_threads(1)
MODES = {"w8a8": ".w8a8.bin", "int8": ".int8.safetensors", "fp32": ".safetensors"}
TOO_LONG = "这段文字展开后太长，请分成短句再试。"
UNREADABLE = "没有可朗读的内容，请输入中文或英文。"


def available():
    """List installed CPU models. MiniTTS verifies the checksum on first use."""
    front = PACKAGE / "spx_tts_frontend"
    if not ((front / "build/src/g2p-frontend").is_file() and (front / "assets/model.bin").is_file()):
        return {}
    runner = (PACKAGE / "build/spx-w8a8").is_file()
    installed = {}
    for voice in VOICES:
        modes = [
            mode for mode, suffix in MODES.items()
            if (mode != "w8a8" or runner) and (PACKAGE / f"{voice}{suffix}").is_file()
        ]
        if modes:
            installed[voice] = modes
    return installed


@lru_cache(maxsize=8)
def _session(voice, mode):
    try:
        return MiniTTS(voice, precision=mode)
    except (ValueError, OSError, RuntimeError) as exc:
        raise ValueError("无法加载本机模型，请检查权重和前端安装。") from exc


def _quantized(session, text, tempo, pitch, intonation):
    phrase, speed = session.prepare(text)
    phones = session.front.phones(phrase)
    if len(phones.ids) > 512:
        raise UtteranceTooLong()
    pairs = zip(phones.ids, phones.stress, strict=True)
    data = (" ".join(f"{i}:{s}" for i, s in pairs) + "\n").encode("ascii")
    command = [*session.command, str(speed), str(speed)]
    if (tempo, pitch, intonation) != (100, 0, 100):
        command.extend(map(str, (tempo, pitch, intonation)))

    # The host consumes one complete line before sending its first PCM block.
    with subprocess.Popen(
        command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
    ) as child:
        try:
            with child.stdin:
                child.stdin.write(data)
            audible, carry = False, b""
            while True:
                if not select.select([child.stdout], [], [], 15)[0]:
                    raise TimeoutError()
                chunk = child.stdout.read1(8192)
                if not chunk:
                    break
                chunk = carry + chunk
                cut = len(chunk) & ~1
                carry = chunk[cut:]
                if cut:
                    audible = audible or any(chunk[:cut])
                    yield chunk[:cut]
            if child.wait(timeout=3) or carry or not audible:
                raise RuntimeError()
        finally:
            if child.poll() is None:
                child.kill()


@torch.inference_mode()
def _torch_audio(session, text, tempo, pitch, intonation):
    if (tempo, pitch, intonation) == (100, 0, 100):
        return session.synth(text)
    with session.lock:
        language = _language(text)
        phrase, base_speed = session.prepare(text, language)
        base_range = 0.95 if session.voice == "E06" and language == "zh" else 1.0
        # The predictor controls phoneme durations and voiced pitch range.
        # The oscillator accepts a natural-log frequency offset in log-F0.
        wave, _ = infer.speak_text(
            session.model, phrase, "default", phonemize=session.front.phones,
            speed=base_speed * (tempo / 100),
            pitch_shift=pitch * math.log(2) / 12,
            pitch_range=base_range * (intonation / 100),
        )
        y = wave.cpu().numpy().reshape(-1)
        if not y.size or not np.isfinite(y).all() or np.max(abs(y)) <= 0.001:
            raise ValueError("Invalid waveform")
        # Match MiniTTS.synth's peak and RMS limits.
        return y * min(0.91 / np.max(abs(y)), 0.082 / np.sqrt(np.mean(y * y)))


def stream(voice, mode, text, tempo=100, pitch=0, intonation=100):
    """Yield raw, sample-aligned audio. Caller serializes use and closes on abort."""
    if (not isinstance(voice, str) or voice not in VOICES
            or not isinstance(mode, str) or mode not in MODES):
        raise ValueError("请选择有效的音色和合成模式。")
    if not isinstance(text, str) or not text.strip() or "\0" in text:
        raise ValueError(UNREADABLE)
    if len(text) > 240:
        raise ValueError("每次最多输入 240 个字。")
    if (type(tempo) is not int or not 75 <= tempo <= 130
            or type(pitch) is not int or not -5 <= pitch <= 5
            or type(intonation) is not int or not 60 <= intonation <= 150):
        raise ValueError("请检查语速、音高和语调起伏。")
    session = _session(voice, mode)
    try:
        if mode == "w8a8":
            yield from _quantized(session, text, tempo, pitch, intonation)
        else:
            # The desktop models normalize the complete waveform. Use the same
            # PCM conversion as the CLI to preserve samples exactly.
            audio = _torch_audio(session, text, tempo, pitch, intonation)
            pcm = BytesIO()
            sf.write(pcm, audio, 24000, format="RAW", subtype="PCM_16", endian="LITTLE")
            yield pcm.getvalue()
    except NothingToPronounce as exc:
        raise ValueError(UNREADABLE) from exc
    except UtteranceTooLong as exc:
        raise ValueError(TOO_LONG) from exc
    except (TimeoutError, subprocess.TimeoutExpired) as exc:
        raise ValueError("合成超时，请缩短文字后重试。") from exc
    except (ValueError, RuntimeError, OSError, IndexError, KeyError) as exc:
        raise ValueError("合成失败，请减少文字或检查中英文输入。") from exc
