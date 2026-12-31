"""CPU-only SPX TTS Mini playground. Stream mono PCM16 as newline-delimited JSON."""

import argparse
import base64
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
import json
import os
from pathlib import Path
import sys
from threading import Lock
from time import perf_counter

ROOT = Path(__file__).resolve().parent
RATE = 24000
LIMITS = {"tempo": (75, 100, 130), "pitch": (-5, 0, 5), "intonation": (60, 100, 150)}


def encode(record):
    return (json.dumps(record, separators=(",", ":")) + "\n").encode()


def parse_request(body, runtime):
    if not isinstance(body, dict) or body.keys() - {"voice", "mode", "text", *LIMITS}:
        raise ValueError
    text = body.get("text")
    if not isinstance(text, str) or any(ord(c) < 32 and c not in "\r\n\t" for c in text):
        raise ValueError
    text.encode("utf-8")  # Reject unpaired surrogates before starting inference.
    if not any(c.isalnum() for c in text):
        return None, "empty"
    if len(text) > 240:
        return None, "too_long"
    voice, mode = body.get("voice"), body.get("mode")
    if not isinstance(voice, str) or not isinstance(mode, str):
        raise ValueError
    if mode not in runtime.available().get(voice, ()):
        return None, "unavailable"
    for key, (lo, default, hi) in LIMITS.items():
        value = body.setdefault(key, default)
        if type(value) is not int or not lo <= value <= hi:
            raise ValueError
    return body, None


class Playground(ThreadingHTTPServer):
    def __init__(self, address, model):
        examples = model / "examples"
        spec = importlib.util.spec_from_file_location("mini_runtime", examples / "esp32/runtime.py")
        self.runtime = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.runtime)
        self.gate = Lock()
        self.local = address[0] == "127.0.0.1"
        self.files = {
            "/": (ROOT / "index.html", "text/html"),
            "/app.js": (ROOT / "app.js", "text/javascript"),
            "/audio.js": (ROOT / "audio.js", "text/javascript"),
            "/style.css": (ROOT / "style.css", "text/css"),
            "/locale.js": (examples / "locale.js", "text/javascript"),
            "/sentences.jsonl": (examples / "sentences.jsonl", "application/x-ndjson"),
            "/mark.svg": (examples / "esp32/mark.svg", "image/svg+xml"),
        }
        super().__init__(address, Handler)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    timeout = 15

    def log_message(self, *args):
        pass  # Keep user text and URLs out of server logs.

    def allowed(self):
        if self.headers.get("Transfer-Encoding"):
            return False
        if not self.server.local:
            # A Space proxies the request, so its public hostname may differ
            # from Host. POST requires a custom header and never enables CORS.
            return True
        host = self.headers.get("Host")
        port = self.server.server_port
        return host in (f"localhost:{port}", f"127.0.0.1:{port}") and (
            self.headers.get("Origin") in (None, f"http://{host}")
        )

    def headers_for(self, status, mime, size=None):
        self.send_response(status)
        self.send_header("Content-Type", mime + "; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Content-Security-Policy",
                         "default-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; "
                         "media-src 'self' blob:; object-src 'none'; base-uri 'none'; "
                         "frame-ancestors " + ("'none'" if self.server.local else "'self' https://huggingface.co"))
        if size is None:
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("X-Accel-Buffering", "no")
        else:
            self.send_header("Content-Length", str(size))
        if self.close_connection:
            self.send_header("Connection", "close")
        self.end_headers()

    def reply(self, status, data, mime="application/json"):
        self.headers_for(status, mime, len(data))
        if self.command != "HEAD":
            self.wfile.write(data)

    def error(self, status, code="invalid"):
        self.close_connection = True
        self.reply(status, encode({"error": code}))

    def do_GET(self):
        if not self.allowed():
            return self.error(403)
        path = self.path.partition("?")[0]
        if path == "/api/info":
            return self.reply(200, encode({"voices": self.server.runtime.available(), "sample_rate": RATE}))
        if path not in self.server.files:
            return self.error(404)
        file, mime = self.server.files[path]
        try:
            data = file.read_bytes()
        except OSError:
            return self.error(404, "unavailable")
        self.reply(200, data, mime)

    do_HEAD = do_GET

    def packet(self, **record):
        line = encode(record)
        self.wfile.write(f"{len(line):X}\r\n".encode() + line + b"\r\n")

    def synthesize(self, args):
        runtime = self.server.runtime
        self.headers_for(200, "application/x-ndjson")
        start = perf_counter()
        samples = 0
        try:
            with closing(runtime.stream(**args)) as frames:
                for pcm in frames:
                    if not samples:
                        first = perf_counter()
                    samples += len(pcm) // 2
                    self.packet(pcm=base64.b64encode(pcm).decode("ascii"))
            if not samples:
                raise ValueError(runtime.UNREADABLE)
            self.packet(samples=samples, first_ms=round((first - start) * 1000, 1),
                        elapsed_ms=round((perf_counter() - start) * 1000, 1))
        except (ConnectionError, TimeoutError):
            raise
        except ValueError as exc:
            codes = {runtime.UNREADABLE: "empty", runtime.TOO_LONG: "too_long"}
            self.packet(error=codes.get(str(exc), "failed"))
        except Exception as exc:
            print("Synthesis failed:", type(exc).__name__, file=sys.stderr)
            self.packet(error="failed")
        self.wfile.write(b"0\r\n\r\n")

    def do_POST(self):
        if (not self.allowed() or self.path != "/api/speak"
                or self.headers.get("X-SPX-Client") != "playground"
                or self.headers.get("Sec-Fetch-Site") not in (None, "same-origin", "none")):
            return self.error(403)
        if self.headers.get_content_type() != "application/json":
            return self.error(415)
        try:
            length, = self.headers.get_all("Content-Length", [])
            size = int(length)
            if not 1 <= size <= 4096:
                return self.error(413)
            data = json.loads(self.rfile.read(size).decode("utf-8"))
            args, error = parse_request(data, self.server.runtime)
        except (ValueError, RecursionError):
            return self.error(400)
        if error:
            return self.error(503 if error == "unavailable" else 400, error)
        if not self.server.gate.acquire(blocking=False):
            return self.error(409, "busy")
        try:
            self.synthesize(args)
        except (ConnectionError, TimeoutError):
            self.close_connection = True
        finally:
            self.server.gate.release()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model-dir", type=Path, default=os.environ.get("SPX_MODEL_DIR", ROOT.parents[1]))
    parser.add_argument("--port", type=int, default=7863)
    parser.add_argument("--host", choices=("127.0.0.1", "0.0.0.0"), default="127.0.0.1")
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("Invalid port.")
    if not (args.model_dir / "examples/esp32/runtime.py").is_file():
        parser.error("Supply --model-dir pointing at a built SPX TTS Mini checkout.")
    with Playground((args.host, args.port), args.model_dir.resolve()) as server:
        print(f"http://{args.host}:{server.server_port}/", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
