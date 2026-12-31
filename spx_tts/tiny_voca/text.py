# Modified by SurdAI for SPX TTS Mini.
"""Token inventory shared with SPX TTS Frontend Lite."""
import json
from dataclasses import dataclass
from pathlib import Path

PAD, BOS, EOS, SP, UNK = "<pad>", "<bos>", "<eos>", "<sp>", "<unk>"
SPECIALS = (PAD, BOS, EOS, SP, UNK)
PUNCTUATION = (",", ".", "?", "!", ";", ":", '"', "'", "(", ")", "—", "…")
CONSONANTS = (
    "p",
    "b",
    "t",
    "d",
    "k",
    "ɡ",
    "f",
    "v",
    "θ",
    "ð",
    "s",
    "z",
    "ʃ",
    "ʒ",
    "h",
    "m",
    "n",
    "ŋ",
    "l",
    "ɹ",
    "j",
    "w",
    "tʃ",
    "dʒ",
    "ɾ",
    "ʔ",
)
VOWELS = (
    "ə",
    "ɐ",
    "ɚ",
    "ᵻ",
    "ɪ",
    "i",
    "iː",
    "ɛ",
    "æ",
    "ʌ",
    "ɑː",
    "ɔ",
    "ɔː",
    "ʊ",
    "uː",
    "ɜː",
    "eɪ",
    "aɪ",
    "ɔɪ",
    "oʊ",
    "aʊ",
    "iə",
    "oː",
    "ɑːɹ",
    "ɔːɹ",
    "oːɹ",
    "ɪɹ",
    "ɛɹ",
    "ʊɹ",
    "aɪɚ",
    "aɪə",
    "əl",
    "n̩",
)


_EXTRA = tuple(
    json.loads(Path(__file__).with_name("mandarin_inventory.json").read_text())
)
OLD_PHONES = CONSONANTS + VOWELS
VOWELS = VOWELS + tuple(
    s for s in _EXTRA if s not in OLD_PHONES and s[0] in "aeiouyəɜɑɔɐɚæɛɪʊɯɵ"
)
PHONES = OLD_PHONES + tuple(s for s in _EXTRA if s not in OLD_PHONES)
# Append-only: changing the order or removing a symbol invalidates checkpoints.
SYMBOLS = SPECIALS + PUNCTUATION + PHONES + ("<lang:zh>", "<lang:en>")
SYMBOL_TO_ID = {symbol: index for index, symbol in enumerate(SYMBOLS)}
PHONE_IDS = frozenset(SYMBOL_TO_ID[p] for p in PHONES) | {SYMBOL_TO_ID[UNK]}


class NothingToPronounce(ValueError):
    """The text has no word, number or letter to say: only marks, emoji and the like."""


@dataclass(frozen=True)
class Phonemized:
    symbols: tuple
    ids: tuple
    stress: tuple
    unknown: tuple

    def __len__(self):
        return len(self.ids)
