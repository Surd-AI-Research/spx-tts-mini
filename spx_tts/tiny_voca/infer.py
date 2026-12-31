# Modified by SurdAI for SPX TTS Mini.
import re

import torch

from .model import UtteranceTooLong
from .text import BOS, NothingToPronounce

# The loudest sample of the audio that ``speak_text`` and the command return.
PEAK = 0.99
# Said when no sentence of a text could be read. The browser demo says the same.
ENGLISH_ONLY = "No pronounceable text"
_SPACE = re.compile(
    "[\\s" + chr(0xFEFF) + "]+"
)  # JavaScript's \s, which the demo uses, takes U+FEFF too
_SENTENCE_END = re.compile(
    r"""(?:(?<=[.!?…])|(?<=[.!?…]["')\]]))\s+(?=["'(\[]?[A-Z0-9])"""
)
_NOT_AN_END = re.compile(
    r"(?:\b(?:mr|mrs|ms|dr|prof|sr|jr|st|vs|etc|no|inc|ltd|co|e\.g|i\.e|a\.m|p\.m)|\b[A-Z])\.$",
    re.IGNORECASE | re.ASCII,
)
_CLAUSE_END = re.compile(r"(?<=[,;:—])\s+")
_TEXT_END = re.compile("[\\s" + chr(0xFEFF) + "]+$")
_CLOSING = "\"'”’)]»"  # these may stand after the last mark: She said "go!"


def sentences(text):
    """The sentences of ``text``, without a break after a title or an initial
    or inside a number. The browser demo splits the same way
    (``web/public/worker.js``); keep the two alike."""
    parts, current = [], ""
    for piece in _SENTENCE_END.split(_SPACE.sub(" ", text).strip()):
        current = f"{current} {piece}" if current else piece
        if not _NOT_AN_END.search(current):
            parts.append(current)
            current = ""
    if current:
        parts.append(current)
    return [part for part in parts if any(char.isalnum() for char in part)]


def finished(text):
    """``text`` with a full stop added when it ends without a mark. Before a
    final mark the voice lengthens the last syllable and lets the sound fall;
    without one the audio breaks off. A face or another sign after the last
    word is no mark ("see you :)"), a comma or a colon is one. The browser
    demo does the same (``web/public/worker.js``); keep the two alike."""
    body = _TEXT_END.sub("", text)
    if not body:
        return text
    last = _SPACE.split(body)[-1]
    if any(char.isalnum() for char in last):
        marked = last.rstrip(_CLOSING)[-1:] in tuple(".!?…,;:")
    else:
        marked = any(char in ".!?…" for char in last) or last in (",", ";", ":")
    return text if marked else body + "."


def shorter(text):
    """``text`` in smaller pieces: cut after commas and the like if it has
    any, else in two between words. ``[]`` for a single word."""
    pieces = _CLAUSE_END.split(text)
    if len(pieces) > 1:
        return pieces
    words = text.split(" ")
    if len(words) < 2:
        return []
    half = (len(words) + 1) // 2
    return [" ".join(words[:half]), " ".join(words[half:])]


def limit_peak(wave, peak=PEAK):
    """``wave`` scaled down as a whole when its loudest sample is above
    ``peak``; quieter audio is returned as it is. The model sometimes peaks
    above 1.0, and that clips when the audio is saved as 16-bit samples."""
    loudest = float(wave.abs().max()) if wave.numel() else 0.0
    return wave * (peak / loudest) if loudest > peak else wave


def _voice(model, phones, voice, speed, pitch_shift, seed, pitch_range):
    """Phonemes -> (float waveform tensor, details): one call of the model."""
    device = next(model.parameters()).device
    # Pack the two input rows and scalar metadata in a single transfer.
    n = len(phones)
    packet = torch.tensor((*phones.ids, *phones.stress, n, model.config.speakers.index(voice)),
                          dtype=torch.long, device=device)
    tokens, stress = packet[:2*n].view(2, n).split(1)
    audio, lengths, details = model.synthesize(
        tokens,
        stress,
        packet[-2:-1],
        packet[-1:],
        speed,
        pitch_shift,
        seed,
        pitch_range,
    )
    audio = audio.cpu()
    if not torch.isfinite(audio).all():
        raise RuntimeError("model produced non-finite audio")
    return audio[0], details  # Unpadded single utterance.


def _trim_leading_pad(wave, phones, details, config):
    """Shorten long unvoiced BOS padding while keeping the approach to speech."""
    if phones.symbols[0] != BOS:
        return wave
    frames = int(details["durations"][0, 0])
    samples = frames * config.hop
    if samples < round(0.18 * config.sample_rate) or bool(
        (details["prosody"][0, :frames, 1] > 0).any()
    ):
        return wave
    keep = round(0.064 * config.sample_rate)
    fade = round(0.020 * config.sample_rate)
    wave = wave[samples - keep :].clone()
    wave[:fade] *= torch.linspace(0, 1, fade, dtype=wave.dtype, device=wave.device)
    return wave


def speak_text(
    model,
    text,
    voice,
    speed=1.0,
    pitch_shift=0.0,
    seed=0,
    pitch_range=1.0,
    peak=PEAK,
    *,
    phonemize,
    trim_leading_pad=False,
):
    """Text of any length -> (float waveform tensor, phonemized utterances).

    The text is read sentence by sentence and the audio is joined. A text that
    ends without a mark gets a full stop (``finished``). A sentence
    too long for one call of the model (``max_tokens`` phonemes or
    ``max_frames`` frames) is cut after commas, then between words. A sentence
    with nothing to pronounce (another script, a face, signs only) is skipped;
    when no sentence could be read, ``NothingToPronounce`` says so. The audio
    is scaled down as a whole when it peaks above ``peak``, so that it can be
    saved as 16-bit samples without clipping; ``peak=None`` returns the
    model's output as it is. The optional trim_leading_pad shortens long
    unvoiced leading padding independently for each generated segment."""
    limit = model.config.max_tokens - 12
    waves, spoken = [], []

    def read(piece):
        try:
            phones = phonemize(piece)
        except NothingToPronounce:
            return
        if len(phones) <= limit:
            try:
                wave, details = _voice(
                    model,
                    phones,
                    voice,
                    speed,
                    pitch_shift,
                    seed + len(waves),
                    pitch_range,
                )
            except UtteranceTooLong:
                pass
            else:
                if trim_leading_pad:
                    wave = _trim_leading_pad(wave, phones, details, model.config)
                waves.append(wave)
                spoken.append(phones)
                return
        pieces = shorter(piece)
        if not pieces:
            if len(piece) < 2:
                raise ValueError("A single token exceeds the model limit")
            mid = len(piece) // 2
            pieces = [piece[:mid], piece[mid:]]
        for part in pieces:
            read(part)

    for sentence in sentences(finished(text)):
        read(sentence)
    if not waves:
        raise NothingToPronounce(f"nothing in the text could be read: {ENGLISH_ONLY}")
    wave = torch.cat(waves)
    return (wave if peak is None else limit_peak(wave, peak)), spoken
