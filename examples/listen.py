"""Serve the SPX TTS Mini listening example on this computer."""

import argparse
from functools import lru_cache
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
import json
from pathlib import Path
import sys
from threading import Lock

import soundfile as sf
import torch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from spx_tts.engine import MiniTTS, VOICES

FORMATS = {"int8": ".int8.safetensors", "fp32": ".safetensors", "w8a8": ".w8a8.bin"}
FILES = {
    "/": ("listen.html", "text/html; charset=utf-8"),
    "/locale.js": ("locale.js", "text/javascript; charset=utf-8"),
    "/sentences.jsonl": ("sentences.jsonl", "application/x-ndjson; charset=utf-8"),
}
busy = Lock()


def available():
    voices = {}
    for voice in VOICES:
        formats = [
            key for key, suffix in FORMATS.items()
            if (HERE.parent / (voice + suffix)).is_file()
        ]
        if formats:
            voices[voice] = formats
    return voices


@lru_cache(maxsize=2)
def session(voice, precision):
    return MiniTTS(voice, precision=precision)


class Handler(BaseHTTPRequestHandler):
    timeout = 15

    def reply(self, status, data, mime="application/json"):
        if isinstance(data, dict):
            data = json.dumps(data).encode()
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        self.wfile.write(data)

    def parse_request(self):
        if not super().parse_request():
            return False
        host = self.headers.get("Host")
        port = self.server.server_port
        local = host in (f"127.0.0.1:{port}", f"localhost:{port}")
        if not local or self.headers.get("Origin") not in (None, f"http://{host}"):
            self.reply(403, {"error": "Open the local URL printed by the server."})
            return False
        return True

    def do_GET(self):
        path = self.path.partition("?")[0]
        if path == "/voices":
            return self.reply(200, available())
        if path not in FILES:
            return self.reply(404, {"error": "Not found."})
        filename, mime = FILES[path]
        try:
            data = (HERE / filename).read_bytes()
        except FileNotFoundError:
            return self.reply(404, {"error": "Missing example file."})
        self.reply(200, data, mime)

    def do_POST(self):
        if self.path != "/synthesize":
            return self.reply(404, {"error": "Not found."})
        if self.headers.get_content_type() != "application/json":
            return self.reply(415, {"error": "Expected application/json."})
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 4096 or "Transfer-Encoding" in self.headers:
                raise ValueError
            body = json.loads(self.rfile.read(size))
            voice, precision, text = body["voice"], body["precision"], body["text"]
            if precision not in available().get(voice, ()):
                raise ValueError
            if not isinstance(text, str) or not text.strip() or len(text) > 240 or "\0" in text:
                raise ValueError
        except (ValueError, KeyError, TypeError, RecursionError):
            return self.reply(400, {"error": "Choose a downloaded voice and enter 1–240 characters."})

        if not busy.acquire(blocking=False):
            return self.reply(409, {"error": "Already synthesizing. Please try again shortly."})
        try:
            tts = session(voice, precision)
            try:
                audio = tts.synth(text)
            except ValueError:
                return self.reply(422, {"error": "Try a shorter passage with pronounceable words."})
            wav = BytesIO()
            sf.write(wav, audio, tts.sample_rate, format="WAV", subtype="PCM_16")
        except (ValueError, RuntimeError, OSError):
            return self.reply(500, {"error": "Check model downloads and run bash build.sh."})
        finally:
            busy.release()
        self.reply(200, wav.getvalue(), "audio/wav")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=7862)
    args = parser.parse_args()
    torch.set_num_threads(1)
    with ThreadingHTTPServer(("127.0.0.1", args.port), Handler) as server:
        print(f"Open http://127.0.0.1:{server.server_port}/", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
