"""Local SPX listening room. Keep user input, PCM and USB on loopback."""
import argparse
import base64
import json
import os
import re
import secrets
import shutil
import threading
import time
import zlib
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

import board
import s3_upgrade
import runtime

HERE = Path(__file__).resolve().parent
FILES = {
    '/': ('index.html', 'text/html; charset=utf-8'),
    '/style.css': ('style.css', 'text/css; charset=utf-8'),
    '/sentences.jsonl': ('../sentences.jsonl', 'application/x-ndjson; charset=utf-8'),
    '/locale.js': ('../locale.js', 'text/javascript; charset=utf-8'),
    '/language.js': ('language.js', 'text/javascript; charset=utf-8'),
    '/errors.js': ('errors.js', 'text/javascript; charset=utf-8'),
    '/app.js': ('app.js', 'text/javascript; charset=utf-8'),
    '/mark.svg': ('mark.svg', 'image/svg+xml'),
}
# Serialize inference and USB separately. There is no queue of stale play commands.
locks = {k: threading.Lock() for k in ('/api/stream', '/api/board')}
locks['/api/s3-upgrade'] = locks['/api/voice'] = locks['/api/board']
# Stops bypass the USB lock, but only the owner of this stream can cancel it.
playbacks = {}
playback_lock = threading.Lock()


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(',', ':')).encode('utf-8')


def validate_voice(obj):
    if type(obj) is not dict or set(obj) != {'device', 'voice'}:
        raise ValueError('切换音色只需指定设备和音色。')
    device, voice = obj['device'], obj['voice']
    if not board.supports(device, voice):
        raise ValueError('所选设备不支持此音色。')
    if not isinstance(device, str) or device not in {p['id'] for p in board.devices()}:
        raise ValueError('请重新选择已连接的 ESP32-S3 或 ESP32-P4。')
    return device, voice


def validate(obj, usb):
    if type(obj) is not dict or not isinstance(obj.get('text'), str):
        raise ValueError('请输入要合成的文字。')
    text = obj['text'].strip()
    if not text or len(text) > 240 or any(ord(x) < 32 and x not in '\r\n\t' for x in text):
        raise ValueError('请输入 1 至 240 个字符。')
    if not any(c.isalnum() for c in text):
        raise ValueError('请加入可朗读的中文、英文或数字。')
    text.encode('utf-8')
    controls = board.settings(obj.get('tempo', 100), obj.get('pitch', 0), obj.get('intonation', 100))
    if usb:
        voice = obj.get('voice')
        if not board.supports(obj.get('device'), voice):
            raise ValueError('所选设备不支持此音色。若没有音色选项，请刷新网页。')
        d, v, n = obj.get('device'), obj.get('volume', 100), obj.get('repeat')
        if not isinstance(d, str) or d not in {p['id'] for p in board.devices()}:
            raise ValueError('请重新选择已连接的 ESP32-S3 或 ESP32-P4。')
        if type(v) is not int or not 0 <= v <= 100 or type(n) is not int or n not in (1, 3):
            raise ValueError('请检查音量和重复次数。')
        return d, text, v, n, voice, controls
    voice, mode = obj.get('voice'), obj.get('mode')
    if voice not in ('E06', 'TW02', 'E01', 'K01') or mode not in ('fp32', 'int8', 'w8a8'):
        raise ValueError('音色或精度无效。')
    return voice, mode, text, *controls


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    timeout = 15

    def log_message(self, *args):
        pass

    def reply(self, status, mime, size=None):
        self.send_response(status)
        self.send_header('Content-Type', mime)
        self.send_header('Cache-Control', 'no-store')
        self.send_header('X-Content-Type-Options', 'nosniff')
        self.send_header('Cross-Origin-Resource-Policy', 'same-origin')
        self.send_header('X-Frame-Options', 'DENY')
        self.send_header('Content-Security-Policy',
            "default-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'; "
            "media-src 'self' blob:; style-src 'self' 'unsafe-inline'; object-src 'none'")
        if size is None:
            self.send_header('Transfer-Encoding', 'chunked')
        else:
            self.send_header('Content-Length', str(size))
        self.end_headers()

    def send_json(self, status, **data):
        payload = encode(data)
        self.reply(status, 'application/json; charset=utf-8', len(payload))
        self.wfile.write(payload)

    def allowed(self, post=False):
        host, origin = self.headers.get('Host'), self.headers.get('Origin')
        port = self.server.server_port
        return (host in (f'127.0.0.1:{port}', f'localhost:{port}') and not self.headers.get('Transfer-Encoding')
                and (not origin or origin == f'http://{host}')
                and self.headers.get('Sec-Fetch-Site') in (None, 'same-origin', 'none')
                and (not post or (origin == f'http://{host}' and
                    self.headers.get('X-SPX-Client') == 'local' and
                    self.headers.get_content_type() == 'application/json')))

    def do_GET(self):
        path = urlsplit(self.path).path
        if not self.allowed():
            return self.send_json(403, error='仅限本机访问。')
        if path == '/api/health':
            return self.send_json(200, service='spx-live', sample_rate=24000, voices=runtime.available())
        if path == '/api/devices':
            return self.send_json(200, **s3_upgrade.device_list())
        if path not in FILES:
            return self.send_json(404, error='没有此资源。')
        f, mime = FILES[path]
        file = HERE/f
        try:
            with file.open('rb') as src:
                self.reply(200, mime, os.fstat(src.fileno()).st_size)
                shutil.copyfileobj(src, self.wfile)
        except FileNotFoundError:
            self.send_json(404, error='本地文件缺失。')
        except (ConnectionError, TimeoutError):
            pass

    def packet(self, **data):
        buf = encode(data) + b'\n'
        self.wfile.write(b'%x\r\n' % len(buf) + buf + b'\r\n')
        self.wfile.flush()

    def synthesize(self, args):
        start = time.perf_counter()
        count = checksum = 0
        self.reply(200, 'application/x-ndjson; charset=utf-8')
        try:
            with closing(runtime.stream(*args)) as frames:
                for frame in frames:
                    if not frame:
                        continue
                    first = round(1000 * (time.perf_counter() - start), 2) if not count else None
                    checksum = zlib.crc32(frame, checksum)
                    count += len(frame)
                    self.packet(pcm=base64.b64encode(frame).decode(), first_ms=first)
            if not count or count % 2:
                raise ValueError('没有生成有效的音频，请调整文本。')
            elapsed = time.perf_counter() - start
            self.packet(samples=count // 2, crc=f'{checksum:08X}', speed=count/48000/elapsed)
        except (ConnectionError, TimeoutError):
            raise
        except ValueError as e:
            self.packet(error=str(e))
        except Exception:
            self.packet(error='无法合成这段文字，请缩短句子或更换精度。')
        self.wfile.write(b'0\r\n\r\n')

    def stop_playback(self, obj):
        if (type(obj) is not dict or set(obj) != {'playback'}
                or not isinstance(obj['playback'], str) or not re.fullmatch(r'[0-9a-f]{32}', obj['playback'])):
            raise ValueError('无效的播放编号。')
        with playback_lock:
            cancel = playbacks.get(obj['playback'])
            if cancel is not None:
                cancel.set()
        if cancel is None:
            return self.send_json(404, error='这次播放已经结束。')
        return self.send_json(200, stopping=True)

    def board_stream(self, args, selecting=False):
        self.reply(200, 'application/x-ndjson; charset=utf-8')
        # Do not interrupt board playback if the page closes.
        alive = True

        def send(**event):
            nonlocal alive
            if alive:
                try:
                    self.packet(**event)
                except (ConnectionError, TimeoutError):
                    alive = False

        playback = None
        try:
            if selecting:
                select = s3_upgrade.select if self.path == '/api/s3-upgrade' else board.select_voice
                selected = select(*args, notify=send)
                send(stage='selected', **selected)
            else:
                playback = secrets.token_hex(16)
                cancel = threading.Event()
                with playback_lock:
                    playbacks[playback] = cancel
                # Older pages only understand loading / ready / sent / playing / done.
                if self.headers.get('X-SPX-Playback') == 'interruptible':
                    send(stage='started', playback=playback)
                runs = board.run(*args[:-1], controls=args[-1], notify=send, cancel=cancel)
                send(stage='done', runs=runs)
        except board.PlaybackStopped:
            send(stage='stopped')
        except (RuntimeError, ValueError) as e:
            send(error=str(e))
        except Exception:
            send(error='无法访问串口，请检查设备和占用情况。')
        finally:
            with playback_lock:
                playbacks.pop(playback, None)
        if alive:
            self.wfile.write(b'0\r\n\r\n')

    def do_POST(self):
        self.close_connection = True
        path = self.path
        if (path not in locks and path != '/api/stop') or not self.allowed(True):
            return self.send_json(403, error='请从本机试听页面发起请求。')
        try:
            size = int(self.headers.get('Content-Length', '0'))
            if not 1 <= size <= 4096:
                raise ValueError('请求长度无效。')
            obj = json.loads(self.rfile.read(size))
            if path == '/api/stop':
                return self.stop_playback(obj)
            if path == '/api/s3-upgrade':
                if self.headers.get('Accept') != 'application/x-ndjson':
                    return self.send_json(400, error='请从本机试听页面发起请求。')
                args = validate_voice(obj)
                s3_upgrade.validate(*args)
            else:
                args = validate_voice(obj) if path == '/api/voice' else validate(obj, path == '/api/board')
        except (json.JSONDecodeError, UnicodeError, RecursionError):
            return self.send_json(400, error='输入内容无法解析。')
        except ValueError as e:
            return self.send_json(400, error=str(e))
        gate = locks[path]
        if not gate.acquire(timeout=0.6 if path == '/api/stream' else 0):
            return self.send_json(409, error='设备或合成服务正忙，请稍后重试。')
        try:
            if path == '/api/stream':
                return self.synthesize(args)
            if path == '/api/s3-upgrade' or (path in ('/api/board', '/api/voice') and self.headers.get('Accept') == 'application/x-ndjson'):
                return self.board_stream(args, selecting=path != '/api/board')
            try:
                if path == '/api/voice':
                    response = board.select_voice(*args)
                else:
                    response = {'runs': board.run(*args[:-1], controls=args[-1])}
            except (RuntimeError, ValueError) as e:
                return self.send_json(422, error=str(e))
            except Exception:
                return self.send_json(503, error='无法访问串口，请检查设备和占用情况。')
            self.send_json(200, **response)
        except (ConnectionError, TimeoutError):
            pass
        finally:
            gate.release()


def main():
    parser = argparse.ArgumentParser(description='Listen locally or stream speech on an ESP32 speaker.')
    parser.add_argument('--port', type=int, default=7861, help='HTTP port on 127.0.0.1')
    parser.add_argument('--s3', help='ESP32-S3 serial device')
    parser.add_argument('--p4', help='ESP32-P4 serial device')
    parser.add_argument('--s3-image', type=Path, help='compatible merged 16 MiB upgrade image')
    parser.add_argument('--s3-baseline', help='SHA-256 of the trusted original 16 MiB flash dump')
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error('Invalid port.')
    if (args.s3_image or args.s3_baseline) and not args.s3:
        parser.error('S3 upgrade requires --s3, --s3-image and --s3-baseline.')
    try:
        board.configure(s3=args.s3, p4=args.p4)
        s3_upgrade.configure(args.s3_image, args.s3_baseline)
    except (OSError, ValueError, RuntimeError) as exc:
        parser.error(str(exc) or 'Check the device and upgrade files.')

    target = 's3' if args.s3 else 'p4' if args.p4 else 'desk'
    with ThreadingHTTPServer(('127.0.0.1', args.port), Handler) as http:
        print(f'http://127.0.0.1:{http.server_port}/?{target}=K01', flush=True)
        http.serve_forever()


if __name__ == '__main__':
    main()
