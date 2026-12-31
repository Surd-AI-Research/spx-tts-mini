"""Resolve English readings that depend on sentence context before synthesis."""

import calendar
import re


_MONTHS = "January February March April May June July August September October November December".split()
_DIGITS = "zero one two three four five six seven eight nine".split()
_LOW = (
    _DIGITS
    + "ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen".split()
)
_TENS = "zero ten twenty thirty forty fifty sixty seventy eighty ninety".split()
_FRACTION = {"½": "a half", "¼": "a quarter", "¾": "three quarters"}
CJK = re.compile(r"[\u3400-\u9fff\u3040-\u30ff\uac00-\ud7af]")
_SPAN = re.compile(r"([(（])([12]\d{3})\s*[-–—]\s*([12]\d{3})([)）])")
_RATIO = re.compile(
    r"(?<![\w.:])(\d{1,3})\s*:\s*([1-9]\d{0,2}(?:,\d{3})+|[1-9]\d{0,5})(?![\d:]|[.,]\d|\w)"
)
_PAIR = re.compile(r"(?<![\w:])(\d{1,2}):([0-5]\d)(?![:\w])")


def _number(n):
    if n < 20:
        return _LOW[n]
    if n < 100:
        return _TENS[n // 10] + (" " + _LOW[n % 10] if n % 10 else "")
    unit, label = (1000, " thousand") if n >= 1000 else (100, " hundred")
    return _number(n // unit) + label + (" " + _number(n % unit) if n % unit else "")


def _year(value):
    y = int(value)
    if 2000 <= y <= 2009:
        return _number(y)
    a, b = divmod(y, 100)
    return _number(a) + (
        " hundred" if not b else (" oh " if b < 10 else " ") + _number(b)
    )


def english_symbols(text):
    text = re.sub(r"#(?=[A-Za-z0-9])", " number ", text)
    text = re.sub(r"(?<!\w)-(?=\d+(?:\.\d+)?\s*°)", "minus ", text)
    text = re.sub(r"(?<!\w)\+(?=\d+(?:\.\d+)?\s*°)", "plus ", text)
    text = re.sub(r"°\s*C\b", " degrees Celsius ", text)
    text = re.sub(r"°\s*F\b", " degrees Fahrenheit ", text)
    return re.sub(
        " +", " ", text.replace("°", " degrees ").replace("#", " hash ")
    ).strip()


_clock = r"(?<![\w:])(?:[01]?\d|2[0-3]):[0-5]\d(?![:\d])"
_rx = re.compile(_clock)
_range = re.compile(f"({_clock})\\s*[-–—]\\s*({_clock})")


def _say(match):
    h, m = map(int, match[0].split(":"))
    if m == 0:
        if not h:
            return "midnight"
        return _number(h) + (" o'clock" if h <= 12 else " hundred")
    return (_number(h) if h else "zero") + (" oh " if m < 10 else " ") + _number(m)


def _spell(code):
    return " ".join(
        _DIGITS[int(c)] if c.isdigit() else c.upper() for c in code if c.isalnum()
    )


def _calendar(match):
    """Read valid day-first dates. Keep ambiguous fractions outside date contexts."""
    day, month = map(int, match.group(1, 2))
    year = match[3] if match.re.groups == 3 else None
    if (
        not 1 <= month <= 12
        or not 1 <= day <= calendar.monthrange(int(year or 2000), month)[1]
    ):
        return match[0]
    suffix = "th" if 10 < day < 14 else {1: "st", 2: "nd", 3: "rd"}.get(day % 10, "th")
    return f"{_MONTHS[month - 1]} {day}{suffix}" + (" " + _year(year) if year else "")


def _file(match):
    stem, extension = match.groups()
    parts = re.findall(r"[A-Za-z]+|[0-9]+|[-_@/]", stem)
    marks = {"_": "underscore", "-": "dash", "@": "at", "/": "slash"}
    words = [marks.get(p, _spell(p) if p.isdigit() else p) for p in parts]
    ext = (
        extension
        if extension.lower() in ("zip", "tar", "log", "doc")
        else _spell(extension)
    )
    return " ".join(words) + " dot " + ext


def identifiers(text):
    """Keep phone groups and opaque IDs distinct from quantities and measurements."""
    text = re.sub(
        r"(?<![\w.-])([\w@-]+(?:/[\w@-]+)*)\.(txt|csv|pdf|html?|jpe?g|png|gif|svg|pptx?|xlsx?|docx?|zip|tar|exe|sh|py|log)\b",
        _file,
        text,
        flags=re.I | re.ASCII,
    )
    text = re.sub(
        r"(?<![\w./-])((?:[a-z]+\.)+[a-z]{2,8})(/[a-zA-Z0-9]+)(?![\w/-]|\.\w)",
        lambda m: m[1].replace(".", " dot ")
        + " slash "
        + (_spell(m[2]) if any(c.isdigit() for c in m[2]) else m[2][1:]),
        text,
    )
    text = re.sub(
        r"\b((?:Pixel|Galaxy|model|phone)\s+)(\d{1,2})a\b",
        lambda m: m[1] + _number(int(m[2])) + " A",
        text,
        flags=re.I,
    )
    text = re.sub(r"\bmacOS\b", "Mac O S", text)
    text = re.sub(
        r"\b[vV](\d+(?:\.\d+)+)\b",
        lambda m: "V "
        + " point ".join(
            _number(int(g)) if len(g) < 4 and not g.startswith("0") else _spell(g)
            for g in m[1].split(".")
        ),
        text,
    )
    text = re.sub(r"(?i)\bref\.\s*no\.", "reference number", text)
    text = re.sub(r"(?i)\bno\.\s*(?=\d)", "number ", text)
    text = re.sub(
        r"(?i)\best\.(?=\s+(?:arrival|departure|time|cost|price|delivery)\b)",
        "estimated",
        text,
    )
    text = re.sub(
        r"(?i)\b(order|claim number|tracking number|parcel number|reference(?: number)?|shipment|transaction ID)"
        r"(\s+(?:is\s+)?)(\d[\d /]{4,}\d)(?![\w/])",
        lambda m: m[1] + m[2] + _spell(m[3]),
        text,
    )
    text = re.sub(
        r"(?i)\b((?:case|invoice|payment|receipt|account|transaction|order)\s+(?:number\s+)?)(\d{3,6}-\d{2,6})\b",
        lambda m: m[1] + _spell(m[2]),
        text,
    )
    text = re.sub(
        r"(?<![\w.])0\d{2,4} +\d{3,4} +\d{3,4}\b", lambda m: _spell(m[0]), text
    )
    text = re.sub(
        r"(?i)\b((?:text|send|sms)\s+(?:\w+\s+)?to\s+)(\d{5,6})\b",
        lambda m: m[1] + _spell(m[2]),
        text,
    )
    text = re.sub(
        r"(?<![\w-])[A-Z]{1,4}-\d{2,6}(?:-[A-Za-z0-9]{1,6})+(?![\w-])",
        lambda m: _spell(m[0]),
        text,
    )
    return text


_EXPIRY = re.compile(
    r"\b((?:exp(?:iry|iration)?\.?|expires?|valid (?:thru|through|until))"
    r"(?: date)?(?: is| on|:)?\s+)(0[1-9]|1[0-2])/(\d{2})(?![\w/])",
    re.I,
)
_NAMED_DATE = re.compile(
    r"(?<![\w./-])(\d{1,2})\s+(" + "|".join(_MONTHS) + r")\b(?:\s+([12]\d{3})\b)?",
    re.I | re.ASCII,
)


def _spoken_dates(text):
    # A payment card shows the last valid month, not a day or a fraction.
    if re.search(r"\b(?:card|credit|debit|payment|bank)\b", text, re.I):
        text = _EXPIRY.sub(
            lambda m: m[1] + _MONTHS[int(m[2]) - 1] + " " + _year("20" + m[3]), text
        )

    def named(m):
        if not m[3] and m[2] in ("may", "march"):
            return m[0]
        day = int(m[1])
        month = _MONTHS.index(m[2].capitalize()) + 1
        if not 1 <= day <= calendar.monthrange(int(m[3] or 2000), month)[1]:
            return m[0]
        return m[2] + " " + str(day) + (", " + m[3] if m[3] else "")

    return _NAMED_DATE.sub(named, text)


def numeric_phrases(text):
    """Use calendar, time, range and measurement context before tokenization."""
    if CJK.search(text):
        return text
    text = _spoken_dates(identifiers(text))
    # A temporal introduction before a new subject can otherwise sound like a
    # number followed by another digit or the beginning of a count.
    text = re.sub(
        r"\b((?:in|since|by|during) (?:1[0-9]{3}|20\d\d)) (?=(?:the|a|an|he|she|it|they|we)\b)",
        r"\1, ",
        text,
        flags=re.I,
    )
    # Separate alternatives in prose without spelling a filesystem slash.
    text = re.sub(
        r"(?<![\w./@-])([a-z]{2,})/([a-z]{2,})(?![\w/@-]|\.\w)",
        lambda m: m[0] if m[0] in ("and/or", "km/hr", "mi/hr") else m[1] + ", " + m[2],
        text,
    )
    if re.search(
        r"\b(?:scores?|scored|won|lost|tied|defeated|victory|record (?:of|against|is))\b",
        text,
        re.I,
    ):
        text = re.sub(
            r"(?<![\w./:-])(\d{1,2})[-–](\d{1,2})(?![\w/:-]|\.\d)",
            lambda m: _number(int(m[1])) + ", " + _number(int(m[2])),
            text,
        )

    text = re.sub(
        r"(?<![\w.])(\d{2})\.(\d{2})\.([12]\d{3})(?!\w|\.\d)", _calendar, text
    )
    if re.search(
        r"\b(?:on|date|runs|covers|shipped|from|arrives|begins|until|due|moved to|deadline|expires)\b",
        text,
        re.I,
    ):
        text = re.sub(r"(?<![\w/])(\d{2})/(\d{2})(?![\w/])", _calendar, text)
    text = re.sub(r"(?<=\d)\s+hp\b", " horsepower", text)
    text = re.sub(r"\s+\+(?=\s+(?:button|key|icon)\b)", " plus", text, flags=re.I)
    comparison = {
        "<": "less than",
        ">": "greater than",
        "≥": "greater than or equal to",
        "≤": "less than or equal to",
    }
    text = re.sub(
        r"(?<=[a-zA-Z] )([<>≥≤])(?=\s*\d)", lambda m: comparison[m[1]] + " ", text
    )

    def interval(m):
        a, b = m.group(1, 2)
        if len(a) == len(b) == 4 and a[0] in "12" and b[0] in "12":
            return _year(a) + " to " + _year(b)
        return _number(int(a)) + " to " + _number(int(b))

    text = re.sub(
        r"(?<![\w./:-])([1-9]\d{0,2}|[12]\d{3})[-–]([1-9]\d{0,2}|[12]\d{3})(?![\w/:-]|\.\d)",
        interval,
        text,
    )
    if re.search(
        r"\b(?:lasted|duration|elapsed|race time|recording|ratio|scale)\b", text, re.I
    ):
        return text
    if text.count(":") >= 2 or re.search(
        r"\b(?:at|until|from|between|clock|by|booked|set for|flight|arrival|departure|alarm)\b",
        text,
        re.I,
    ):
        text = _rx.sub(_say, _range.sub(r"\1 to \2", text))
    return text


def clock_fallback(text, normalized):
    if re.search(r"[一-龥]", text) or not re.search(r"[一-龥]", normalized):
        return text
    if re.search(
        r"\b(?:lasted|duration|elapsed|race time|recording|ratio|scale)\b", text, re.I
    ):
        return text
    return _rx.sub(_say, _range.sub(r"\1 to \2", text))


def refine_en(text, normalize):
    if CJK.search(text):
        return text
    out = re.sub(
        r"(?<![\w./-])([1-9]\d{0,3})([½¼¾])(?=\s|$|[.,;!?])",
        lambda m: _number(int(m[1])) + " and " + _FRACTION[m[2]],
        text,
    )
    out = re.sub(
        r"(?i)\bvol\.\s+(?=\d+\b)",
        lambda m: "Volume " if m[0][0].isupper() else "volume ",
        out,
    )
    if ":" not in out and not _SPAN.search(out):
        return out
    # Ratios and durations may resemble clock times even in English.
    if not CJK.search(normalize(out)) and not re.search(
        r"\b(?:scale|ratio|duration|elapsed|race time|recording|lasted)\b", out, re.I
    ):
        return out

    def span(m):
        a, b = m[2], m[3]
        if int(b) < int(a):
            return m[0]
        return m[1] + _year(a) + " to " + _year(b) + m[4]

    out = _SPAN.sub(span, out)
    # Avoid interpreting an unrelated clock time in the same sentence.
    if out.count(":") != 1:
        return out

    def ratio(m):
        n = int(m[2].replace(",", ""))
        if n >= 1000000:
            return m[0]
        return _number(int(m[1])) + " to " + _number(n)

    if re.search(r"\b(?:scale|ratio)\b", out, re.I):
        out = _RATIO.sub(ratio, out)
    elif re.search(r"\b(?:lasted|duration|elapsed|race time|recording)\b", out, re.I):

        def pair(m):
            a, b = map(int, m.groups())
            return _number(a) + (" oh " if b < 10 else " ") + _number(b)

        out = _PAIR.sub(pair, out)
    return out


# Simple full web addresses. Skip credentials, ports, query strings, non-ASCII and fragments.
_web = re.compile(
    r"(?<![\w@./-])(?P<prefix>https?://|www\.)(?P<host>(?:[a-z]+\.)+[a-z]{2,12})(?P<path>(?:/[a-z]+)*)(?=[,;!)]?(?:\s|$)|\.(?:\s|$))",
    re.ASCII,
)


def literal_web(text):
    if re.search(r"[\u3400-\u9fff\u3040-\u30ff\uac00-\ud7af]", text):
        return text

    def sub(m):
        p = m["prefix"]
        first = (
            "W W W dot "
            if p == "www."
            else " ".join(p[:-3].upper()) + " colon slash slash "
        )
        return (
            first + m["host"].replace(".", " dot ") + m["path"].replace("/", " slash ")
        )

    return _web.sub(sub, text)


def prepare(text, normalize, web=True):
    """Apply sentence-level readings before the C++ tokenizer splits clauses."""
    if web:
        text = literal_web(text)
    text = numeric_phrases(english_symbols(text))
    if ":" in text:
        text = clock_fallback(text, normalize(text))
    return refine_en(text, normalize)
