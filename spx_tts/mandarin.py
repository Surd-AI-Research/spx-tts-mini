"""Conservative spoken forms for Mandarin calendar years and mixed-script IDs."""

import calendar
import re

_SPOKEN_NAMES = frozenset((
    "AI API ASR BPE CER CNN CPU CRC CSS CSV CTC DMA DNN DNS DSP FFT FPGA GPS GPT GPU "
    "HDMI HTML HTTP HTTPS ID IOT IP LCD LLM LSTM MFCC ML MLP NLP NPU OCR PCM PDF RGB "
    "RMS RNN RTF SDK SNR SPI SPX SSD SSH TCP TTS UI URL USB UUID VAD WER XML ADC BLE "
    "BMS CDN CLI CVV DDR EMMC ESP GPIO IIR IPC IRQ MCU NFC NVME OTA PCB PCI PWM RFID "
    "RTC RTP SBC SDIO SDR SMS SMTP SSID TLS TV UDP UHF VHF VPN XHR OPENAI CHATGPT FP "
    "BF INT "
).split())
_DIGITS = str.maketrans("0123456789", "零一二三四五六七八九")
_IDENTIFIER = re.compile(
    r"(?<![A-Za-z0-9])([A-Z](?:\s*[A-Z]){1,4})\s+(0\d{3}|\d{2,4}(?=[A-Z](?![A-Za-z])))(?:\s*([A-Z])(?![A-Za-z0-9]))?"
)


def normalize_mandarin_structured(text):
    def identifier(m):
        letters = " ".join(m[1].replace(" ", ""))
        number = m[2].translate(_DIGITS)
        return f"{letters} {number}" + (f" {m[3]}" if m[3] else "")

    return _IDENTIFIER.sub(identifier, text)


_GREEK = {
    "α": "阿尔法",
    "β": "贝塔",
    "γ": "伽马",
    "δ": "德尔塔",
    "ε": "艾普西隆",
    "θ": "西塔",
    "λ": "兰姆达",
    "μ": "缪",
    "σ": "西格玛",
    "π": "派",
    "ω": "欧米伽",
}


def spell_scientific_letters(text):
    # A Greek symbol immediately attached to a Chinese scientific term is a letter name.
    # Leave Latin units such as μg and foreign words intact.
    return re.sub(
        r"(?<![A-Za-zα-ω])([αβγδεθλμσπω])[-‐‑]?(?=[\u3400-\u9fff])",
        lambda match: _GREEK[match[1]],
        text,
    )


_DATE = re.compile(
    r"(?<!\d)(?:([12]\d{3})\s*年\s*)?(\d{1,2})\s*月(?:\s*(\d{1,2})\s*([日号]))?"
)


def _month_day(value):
    tens, ones = divmod(value, 10)
    prefix = str(tens).translate(_DIGITS) if tens > 1 else ""
    if tens:
        prefix += "十"
    return prefix + (str(ones).translate(_DIGITS) if ones else "")


def _calendar_date(match):
    year, month, day, suffix = match.groups()
    # Keep calendar years numeric for the native frontend. It needs the
    # full context to distinguish year ranges from counts in the same clause.
    if year:
        return match[0]
    month = int(month)
    if not 1 <= month <= 12:
        return match[0]
    if day and not 1 <= int(day) <= calendar.monthrange(2000, month)[1]:
        return match[0]
    return (
        _month_day(month)
        + "月"
        + (_month_day(int(day)) + suffix if day else "")
    )


_CARD_EXPIRY = re.compile(
    r"((?:有效期|到期日|有效至)[^。！？；\d/]{0,16})(0[1-9]|1[0-2])/(\d{2})(?![\d/])"
)
_FILE = re.compile(
    r"(?<![\w./-])([a-z][a-z0-9_-]*)\.(png|jpe?g|svg|txt|csv|pdf|xlsx?|pptx?|docx?)(?![\w./-])",
    re.I | re.ASCII,
)


def _filename(match):
    stem, extension = match.groups()
    stem = stem.translate(_DIGITS).replace("_", "下划线").replace("-", "横杠")
    return stem + "点" + " ".join(extension.upper())


def prepare(text):
    if "卡" in text:
        text = _CARD_EXPIRY.sub(
            lambda m: m[1]
            + ("20" + m[3]).translate(_DIGITS)
            + "年"
            + _month_day(int(m[2]))
            + "月",
            text,
        )
    if "." in text and re.search(r"文件|保存为|附件|下载|上传", text):
        text = _FILE.sub(_filename, text)
    # Expand standalone month/day expressions, including spaced fields.
    text = _DATE.sub(_calendar_date, text)
    text = re.sub(r"(?<=[一-鿿])\s*—{1,2}\s*(?=[一-鿿])", "，", text)
    text = re.sub(
        r"(?<=公元前)\s*([1-9]\d{3})(?=\s*年)", lambda m: m[1].translate(_DIGITS), text
    )
    text = re.sub(r"(?<=[一-鿿])[·・‧•](?=[一-鿿])", "", text)
    text = re.sub(r"(?<=[一-鿿])\s*[-/]\s*(?=[一-鿿])", "、", text)
    text = re.sub(
        r"(?<![A-Za-z])(UTC|GMT)\s+([01]\d[0-5]\d|2[0-3][0-5]\d)(?!\d)",
        lambda m: " ".join(m[1]) + " " + m[2].translate(_DIGITS),
        text,
    )
    def year_range(m):
        first, separator, last = m.groups()
        left = text[:m.start()].rstrip()
        if left.endswith(("需要", "需", "历时", "耗时", "长达", "持续", "经过", "约", "用时")):
            return f"{first} {separator} {last} "
        return first + ("年到" if separator == "到" else "年至") + last

    text = re.sub(
        r"(?<!\d)([12]\d{3})\s*([-–—~～至到])\s*([12]\d{3})(?=\s*年)",
        year_range,
        text,
    )
    # Leave technical initialisms intact for the shared English frontend.
    # Only split ordinary product names at internal camel-case boundaries.
    def split_name(m):
        word = m[0]
        if word.upper() in _SPOKEN_NAMES:
            return word
        # Preserve case-sensitive symbols after numeric quantities. A
        # boundary in "kWh" or "mAh" would change the value of a unit.
        if len(word) <= 5 and word[0].islower():
            pos = m.start()
            while pos and text[pos - 1].isspace():
                pos -= 1
            if pos and text[pos - 1].isdigit():
                return word
        return re.sub(r"(?<=[a-z])(?=[A-Z][a-z])", " ", word)

    text = re.sub(r"[A-Za-z]+", split_name, text)
    # Parenthesized life dates, where the 年 suffix is usually omitted.
    text = re.sub(
        r"([（(])\s*([12]\d{3})\s*[-–—~～]\s*([12]\d{3})\s*([）)])",
        lambda m: (
            m[1] + m[2].translate(_DIGITS) + "至" + m[3].translate(_DIGITS) + m[4]
            if m[2] <= m[3]
            else m[0]
        ),
        text,
    )
    return spell_scientific_letters(normalize_mandarin_structured(text))
