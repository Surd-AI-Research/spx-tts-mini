"""Map SPX TTS Frontend Lite clauses to the acoustic model inventory."""

import subprocess
import threading

from .tiny_voca.text import NothingToPronounce, Phonemized, SYMBOLS, SYMBOL_TO_ID


class Frontend:
    def __init__(self, root):
        self._worker = None
        self._lock = threading.Lock()
        self.binary = root / "build/src/g2p-frontend"
        self.assets = root / "assets"
        if not self.binary.is_file():
            raise RuntimeError("Run bash build.sh first")
        if not (self.assets / "model.bin").is_file():
            raise RuntimeError("Run python download.py frontend first")

    def _run(self, text, *args, literal=True):
        result = subprocess.run(
            [self.binary, *args, *(["--literal"] if literal else []), "--document"],
            input=text, capture_output=True, encoding="utf-8",
        )
        if result.returncode:
            message = result.stderr.strip()
            if "no readable text" in message:
                raise NothingToPronounce(message)
            raise RuntimeError(message or "SPX TTS Frontend Lite failed")
        return result.stdout.strip()

    def normalize(self, text):
        return self._run(text, "--normalize")

    def _stop(self):
        worker, self._worker = self._worker, None
        if worker is not None:
            worker.terminate()
            worker.wait()
            try:
                worker.stdin.close()
            except BrokenPipeError:
                pass
            worker.stdout.close()

    def close(self):
        with self._lock:
            self._stop()

    def _desktop(self, text):
        payload = text.encode("utf-8")
        if len(payload) > (16 << 20):
            return self._run(text, self.assets, "--desktop")
        with self._lock:
            if self._worker is None:
                self._worker = subprocess.Popen(
                    [self.binary, self.assets, "--desktop", "--literal", "--framed"],
                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                )
            worker = self._worker
            try:
                worker.stdin.write(str(len(payload)).encode() + b"\n" + payload)
                worker.stdin.flush()
                header = worker.stdout.readline(32)
                if header[:1] not in (b"E", b"O") or not header[1:].strip().isdigit():
                    raise OSError("Unexpected frontend response")
                size = int(header[1:])
                response = worker.stdout.read(size)
                if len(response) != size:
                    raise OSError("Truncated frontend response")
            except OSError:
                self._stop()
                return self._run(text, self.assets, "--desktop")
            output = response.decode("utf8").strip()
            if header[:1] == b"E":
                if "no readable text" in output:
                    raise NothingToPronounce(output)
                raise RuntimeError(output)
            return output

    def phones(self, text):
        lines = self._desktop(text)
        tokens = [(SYMBOL_TO_ID["<bos>"], 0)]
        language = None
        for line in lines.splitlines():
            fields = line.split()
            body = [tuple(map(int, pair.split(":"))) for pair in fields[2:-1]]
            if not body:
                continue
            # The embedded frontend emits independent clauses. Desktop synthesis
            # keeps punctuation and carries language markers across clauses.
            if language == body[0][0]:
                body = body[1:]
            for token, stress in body:
                if SYMBOLS[token] in ("<lang:zh>", "<lang:en>"):
                    language = token
                tokens.append((token, stress))
        if language is None:
            raise NothingToPronounce("No readable text")
        tokens.append((SYMBOL_TO_ID["<eos>"], 0))
        ids, stress = zip(*tokens)
        return Phonemized(tuple(SYMBOLS[i] for i in ids), ids, stress, ())

    def stream_phones(self, text):
        """Keep each device clause's BOS/EOS and language markers."""
        clauses = []
        for part in _device_segments(text):
            try:
                lines = self._run(part, self.assets, literal=False)
            except NothingToPronounce:
                # Closing quotes and other punctuation can follow a full stop.
                continue
            for line in lines.splitlines():
                _, _, phones = line.partition(" ")
                if phones:
                    clauses.append(phones)
        if not clauses:
            raise NothingToPronounce("No readable text")
        return ("\n".join(clauses) + "\n").encode("ascii")


def _device_segments(text):
    """Match the bounded, single-packet ESP32-S3 text request."""
    pending = []
    pause_limit = 6
    for char in text:
        end = char in "。！？!?；;\n"
        pause = char in "，、："
        if not pending and (end or pause or ord(char) <= 32):
            continue
        pending.append(char)
        n = len(pending)
        if end or (pause and n >= pause_limit):
            yield "".join(pending)
            pending.clear()
            pause_limit = 24
    if pending:
        yield "".join(pending)
