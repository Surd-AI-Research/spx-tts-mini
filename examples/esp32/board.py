"""Local ESP32-S3 and ESP32-P4 speaker bridge. Port listing never opens serial."""

from contextlib import contextmanager
from pathlib import Path
import hashlib
import json
import re
import struct
from threading import Lock
import time
import zlib

import serial


_ROOT = Path(__file__).resolve().parents[2]
_WEIGHTS = json.loads((_ROOT / "voices.json").read_text(encoding="utf-8"))
_PROFILES = {"s3": (240, 8 * 1024**2), "p4": (400, 32 * 1024**2)}
_PORTS: dict[str, Path] = {}
_TTY = re.compile(r"/dev/tty(?:ACM|USB)[0-9]+")
VOICES = ("K01", "E06")
_UPLOAD_VOICES = ("E01", "TW02")
QUAD_VOICES = VOICES + _UPLOAD_VOICES
_READY_TIMEOUT = 7
_SWITCH_TIMEOUT = 10
_BUSY = Lock()


def configure(s3: str | None = None, p4: str | None = None) -> None:
    """Bind board names to explicit Linux serial ports at server startup."""
    global _PORTS
    ports = {}
    targets = set()
    for board, value in (("s3", s3), ("p4", p4)):
        if value is None:
            continue
        path = Path(value)
        if not _TTY.fullmatch(str(path)) and not (
            path.parent in (Path("/dev/serial/by-id"), Path("/dev/serial/by-path"))
            and path.name != ".."
        ):
            raise ValueError(f"Invalid --{board} port. Use a USB tty or /dev/serial/by-id/ path.")
        target = path.resolve()
        if target in targets:
            raise ValueError("S3 and P4 must use different serial ports.")
        targets.add(target)
        # Retain the original symlink across USB disconnects and re-enumeration.
        ports[board] = path
    _PORTS = ports


def device_path(device: str) -> Path:
    """Return the configured port without opening it or following symlinks."""
    if not isinstance(device, str) or device not in _PORTS:
        raise ValueError("未找到所选的 USB 设备，请检查连接并刷新设备列表。")
    return _PORTS[device]


def supports(device, voice):
    # Firmware capabilities are checked against SPX_READY before each switch.
    return isinstance(device, str) and device in _PORTS and voice in QUAD_VOICES


def devices() -> list[dict]:
    """List only configured, connected ports. Never probe an unknown device."""
    items = []
    targets = set()
    for board, path in _PORTS.items():
        try:
            target = path.resolve(strict=True)
            if not _TTY.fullmatch(str(target)) or not target.is_char_device():
                continue
            if target in targets:
                return []  # Two aliases now point to the same physical port.
            targets.add(target)
            items.append({"id": board, "label": target.name, "board": board})
        except (OSError, RuntimeError):
            continue  # Device disconnected while enumerating.
    return items


class PlaybackStopped(Exception):
    """The current utterance and any remaining takes were cancelled."""


def _check_cancel(cancel):
    if cancel is not None and cancel.is_set():
        raise PlaybackStopped()


def _receive(port, prefix, timeout, step, playing=None, cancel=None):
    deadline = time.monotonic() + timeout
    line = bytearray()
    while time.monotonic() < deadline:
        _check_cancel(cancel)
        line += port.read_until(size=1024)
        if len(line) > 1024:
            raise RuntimeError("设备返回数据过长，请确认已使用配套试听固件。")
        if not line.endswith(b"\n"):
            continue
        message = line.decode("utf-8", errors="replace").strip()
        line.clear()
        if message.startswith(prefix):
            return message
        if playing and message == "SPX_PLAYING stream":
            playing()
            continue
        if message.startswith(("SPX_VOICE_ERROR", "SPX_ERROR voice")):
            raise RuntimeError("设备无法载入所选音色，请检查固件与权重。")
        if message.startswith(("SPX_ERROR", "SPX_TEXT_ERROR")):
            raise RuntimeError("板端合成失败，请缩短文本并确认含有可朗读的内容。")
        if message.startswith("SPX_AUDIO_ERROR"):
            raise RuntimeError("板载音频设置失败，请检查 ES8311 和功放接线。")
        if message.startswith(("Guru Meditation", "abort()")):
            raise RuntimeError("板端程序异常，请等待设备重启后重试。")
        if "_READY " in message:
            raise RuntimeError("设备固件不匹配或刚刚重启，请确认已刷入配套 W8A8 固件。")
    raise RuntimeError(f"{step}超时，请确认设备已启动试听固件，且 USB 串口未被占用。")


def _field(line, name):
    values = [field.split("=", 1)[1] for field in line.split() if field.startswith(name + "=")]
    if len(values) != 1 or not values[0]:
        raise RuntimeError("板端状态不完整，请确认已刷入配套 W8A8 固件。")
    return values[0]


def _number(line, name):
    value = _field(line, name)
    if not re.fullmatch(r"-?[0-9]+", value):
        raise RuntimeError("板端返回的数值格式有误，请检查配套固件。")
    return int(value)


def _result(line, voice):
    if _field(line, "voice") != voice:
        raise RuntimeError("板端实际播放音色与所选音色不一致，已停止后续播放。")
    samples = _number(line, "samples")
    elapsed = _number(line, "generation_us")
    first_pcm = _number(line, "ttft_us")
    play_us = _number(line, "play_us")
    gaps = _number(line, "gap_samples")
    crc = _field(line, "pcm_crc")
    if (_number(line, "ok") != 1 or _number(line, "dma_samples") != samples
            or samples <= 0 or elapsed <= 0 or first_pcm < 0 or play_us < 0
            or gaps < 0 or not re.fullmatch(r"[0-9a-fA-F]{8}", crc)):
        raise RuntimeError("板端未完整播放音频，无法确认本次测试结果。")
    result = {
        "voice": voice,
        "duration": samples / 24000,
        "first_pcm_ms": first_pcm / 1000,
        "first_ms": play_us / 1000,  # First output DMA, not first generated PCM.
        "generation_ms": elapsed / 1000,
        "speed": samples * 1_000_000 / (24000 * elapsed),
        "gaps": gaps,
        "crc": crc.lower(),
    }
    # Same time origin as play_us, including front-end, queue and input waits.
    if " total_us=" in line:
        result["stream_ms"] = _number(line, "total_us") / 1000
    return result


def settings(tempo=100, pitch=0, intonation=100):
    for value, low, high, label in (
            (tempo, 75, 130, '语速百分比'), (pitch, -5, 5, '音高半音数'),
            (intonation, 60, 150, '语调起伏百分比')):
        if type(value) is not int or not low <= value <= high:
            raise ValueError(f'{label}应为 {low} 到 {high} 的整数。')
    return tempo, pitch, intonation


def _profile(port, board, controls=False):
    port.write(b"?")
    reply = _receive(port, "SPX_READY ", _READY_TIMEOUT, "等待设备响应")
    if (_number(reply, "cpu_mhz"), _number(reply, "psram")) != _PROFILES[board]:
        raise RuntimeError(f"设备与 ESP32-{board.upper()} 试听配置不匹配，未发送文本。")
    if _number(reply, "audio") != 1:
        raise RuntimeError("板载音频未就绪，请检查 ES8311 和功放接线。")
    current = _field(reply, "voice")
    voices = _field(reply, "voices").split(",")
    # The order is part of the USB protocol. E01 uses slot 2 and TW02 slot 3.
    quad = voices == list(QUAD_VOICES) and _field(reply, "upload") == "1"
    if _field(reply, "w8a8") != "1" or (not quad and sorted(voices) != sorted(VOICES)):
        raise RuntimeError("设备未运行配套 W8A8 试听固件，未发送文本。")
    if controls and _field(reply, "prosody") != "1":
        raise RuntimeError("当前固件不支持语速和语调调节。")
    names = _field(reply, "cached").split(",") if quad else voices
    cached = set(names)
    # P4 has two volatile slots. S3 shares one working buffer, so the
    # current voice is the only possible cached voice outside flash.
    if (current not in cached or len(cached) != len(names)
            or not set(VOICES) <= cached <= set(voices)
            or (board == "s3" and cached != {*VOICES, current})):
        raise RuntimeError("板端音色缓存信息不匹配，未发送文本。")
    native = quad and "stop=1" in reply.split() and _field(reply, "stop") == "1"
    if board == "s3" and quad and not native:
        raise RuntimeError("设备未运行配套 W8A8 试听固件，未发送文本。")
    return current, cached, quad, native


def _current_voice(port, *, board="s3", controls=False):
    return _profile(port, board, controls)[0]


def _transfer(port, voice, data, speed, notify, cancel, *, board):
    # Keep weights out of the browser. Only a compiled-in slot may be filled.
    port.write(f"u{QUAD_VOICES.index(voice)}{speed}".encode("ascii"))
    line = _receive(port, ("SPX_UPLOAD ", "SPX_LOADED "), 4, f"等待 {board.upper()} 接收音色")
    if _field(line, "voice") != voice or _number(line, "bytes") != len(data):
        raise RuntimeError("设备请求的音色或长度不正确。")
    if line.startswith("SPX_UPLOAD "):
        block = _number(line, "block")
        baud = _number(line, "baud")
        if block != 16384 or baud != speed * 1_000_000:
            raise RuntimeError("设备的传输设置不匹配。")
        original_timeout = port.timeout
        canceled = False
        try:
            # Only the P4 UART bridge needs a line-rate change. S3 uses
            # native USB Serial/JTAG and echoes the same protocol fields.
            if board == "p4":
                port.baudrate = baud
            port.timeout = 3
            time.sleep(.06)
            notify(stage="upload", voice=voice, received=0, total=len(data))
            for offset in range(0, len(data), block):
                if cancel is not None and cancel.is_set():
                    canceled = True
                    port.write(b"\xff" * 8)
                    port.read_until(size=16)
                    break
                part = data[offset:offset+block]
                frame = struct.pack("<II", offset, zlib.crc32(part)) + part
                for attempt in range(3):
                    port.write(frame)
                    ack = port.read_until(size=16).strip()
                    if ack == b"OK":
                        break
                    if ack != b"RETRY" or attempt == 2:
                        raise RuntimeError(f"{board.upper()} 音色传输在 {offset} 字节中断，请重试。")
                notify(stage="upload", voice=voice, received=offset+len(part), total=len(data))
        finally:
            if board == "p4":
                port.baudrate = 115200
            port.timeout = original_timeout
        if canceled:
            _receive(port, "SPX_VOICE_ERROR ", 4, "取消载入")
            raise PlaybackStopped()
        line = _receive(port, "SPX_LOADED ", 5, "校验音色")
    if (_field(line, "voice") != voice or _number(line, "bytes") != len(data)
            or _field(line, "crc") != f"{zlib.crc32(data):08x}"):
        raise RuntimeError(f"{board.upper()} 音色校验未通过。")


def voice_data(voice):
    if voice not in QUAD_VOICES:
        raise ValueError("所选设备不支持此音色。")
    try:
        data = (_ROOT / f"{voice}.w8a8.bin").read_bytes()
    except OSError as e:
        raise RuntimeError(f"请检查本机的 {voice} W8A8 权重文件。") from e
    if len(data) != 5531895 or hashlib.sha256(data).hexdigest() != _WEIGHTS[voice]["w8a8_sha256"]:
        raise RuntimeError(f"{voice} W8A8 权重校验失败，未向设备传输。")
    return data


def _upload(port, voice, notify, cancel, *, board):
    data = voice_data(voice)
    speeds = (4, 2, 1) if board == "p4" else (4,)
    for speed in speeds:
        _check_cancel(cancel)
        try:
            _transfer(port, voice, data, speed, notify, cancel, board=board)
            return
        except (RuntimeError, ValueError):
            if speed == speeds[-1]:
                raise
            # A failed frame times out on the device, which frees the slot
            # and returns to 115200. Verify before negotiating a slower rate.
            time.sleep(2.35)
            port.reset_input_buffer()
            _, cached, quad, _ = _profile(port, board, True)
            if not quad:
                raise
            if voice in cached:
                return


def _select_voice(port, voice, send_event, *, board="s3", controls=False, info=None, cancel=None):
    current, cached, quad, native = _profile(port, board, controls)
    if info is not None:
        info.update(quad=quad, native=native, uploaded=False)
    if current == voice:
        return 0
    _check_cancel(cancel)
    send_event(stage="loading", voice=voice)
    if voice not in cached:
        if not quad or voice not in _UPLOAD_VOICES:
            raise RuntimeError("当前板载固件仅支持 K01 和 E06，未发送文本。")
        _upload(port, voice, send_event, cancel, board=board)
        if info is not None:
            info["uploaded"] = True
    _check_cancel(cancel)
    port.write(b"v" + voice.encode("ascii"))
    reply = _receive(port, "SPX_VOICE ", _SWITCH_TIMEOUT, "切换音色")
    switch_us = _number(reply, "switch_us")
    if (switch_us < 0 or _field(reply, "voice") != voice
            or _current_voice(port, board=board, controls=controls) != voice):
        raise RuntimeError("设备未确认切换到所选音色，未发送文本。")
    return switch_us / 1000


@contextmanager
def _connection(device):
    """Allow only one serial transaction, including verification and voice loading."""
    board = next((item["board"] for item in devices() if item["id"] == device), None)
    if not isinstance(device, str) or board is None:
        raise ValueError("未找到所选的 USB 设备，请检查连接并刷新设备列表。")
    if not _BUSY.acquire(blocking=False):
        raise RuntimeError("设备正忙，请稍后重试。")
    try:
        with serial.Serial(str(device_path(device)), 115200, timeout=0.2,
                           write_timeout=3, exclusive=True) as port:
            port.reset_input_buffer()
            yield port, board
    except serial.SerialTimeoutException as error:
        raise RuntimeError("向设备发送数据超时，请检查 USB 连接。") from error
    except (OSError, serial.SerialException) as error:
        raise RuntimeError("串口不可用，请检查设备连接和访问权限，并关闭其他串口监视器。") from error
    finally:
        _BUSY.release()


def _ignore_event(**_kwargs):
    pass


def select_voice(device: str, voice: str, notify=None) -> dict:
    """Check the active voice, load it if needed and verify the result without playback."""
    if not supports(device, voice):
        raise ValueError("所选设备不支持此音色。")
    with _connection(device) as (port, board):
        info = {}
        switch_ms = _select_voice(port, voice, notify or _ignore_event, board=board, info=info)
        result = {"board": board, "voice": voice, "switch_ms": switch_ms}
        if info["quad"]:
            result["uploaded"] = info["uploaded"]
        return result


def _volume(port, volume):
    port.write(f"a{volume:03d}".encode("ascii"))
    if _receive(port, "SPX_VOLUME ", 3, "设置音量") != f"SPX_VOLUME {volume}":
        raise RuntimeError("设备未确认所选音量，未发送文本。")


def _interrupt(port, board, voice, volume):
    # Older dual-voice firmwares process serial commands synchronously.
    # Pulse EN only on this verified connection while a 'p' is outstanding.
    # Release boot select before reset. Never enter the loader or write flash.
    port.rts = False
    port.dtr = False
    port.rts = True
    try:
        time.sleep(.1)
    finally:
        port.rts = False
    # Wait for the boot banner, not an arbitrary delay or a stale playback reply.
    _receive(port, "SPX_READY ", 10, "等待停播后设备重新就绪")
    _select_voice(port, voice, _ignore_event, board=board, controls=True)
    _volume(port, volume)


def run(device: str, text: str, volume: int, repeat: int, voice: str, notify=None, *, controls=(100, 0, 100), cancel=None) -> list[dict]:
    """Play on board and report actual metrics, including any underruns or CRC differences."""
    tempo, pitch, intonation = settings(*controls)
    if not supports(device, voice):
        raise ValueError("所选设备不支持此音色。")
    if not isinstance(text, str) or not text.strip() or "\x00" in text:
        raise ValueError("请输入可朗读的文本。")
    try:
        data = text.encode("utf-8")
    except UnicodeEncodeError as error:
        raise ValueError("输入中含有无法编码的字符。") from error
    if len(data) > 1280:
        raise ValueError("板端文本不能超过 1280 个 UTF-8 字节。")
    if type(volume) is not int or not 0 <= volume <= 100:
        raise ValueError("音量必须为 0 到 100 之间的整数。")
    if type(repeat) is not int or repeat not in (1, 3):
        raise ValueError("请选择播放 1 次或 3 次。")
    # Bind settings to this text and protect both with one checksum.
    payload = bytes((tempo, pitch + 12, intonation)) + data
    packet = payload + zlib.crc32(payload).to_bytes(4, "little")
    send_event = notify or _ignore_event
    results = []
    _check_cancel(cancel)
    with _connection(device) as (port, board):
        _check_cancel(cancel)
        info = {}
        switch_ms = _select_voice(port, voice, send_event, board=board, controls=True, info=info, cancel=cancel)
        send_event(stage="ready", board=board, firmware="quad" if info["quad"] else "dual",
                   voice=voice, switch_ms=switch_ms)
        _check_cancel(cancel)
        _volume(port, volume)
        request = b"p" + packet.hex().encode("ascii") + b"\n"
        if cancel is not None:
            port.timeout = .025
        for take in range(1, repeat + 1):
            _check_cancel(cancel)
            port.write(request)
            send_event(stage="sent", take=take)
            try:
                result = _receive(
                    port, "SPX_RESULT stream ", max(45, 15 + len(data) * 0.55 * max(1.0, 100 / tempo)),
                    "等待播放完成", lambda: send_event(stage="playing", take=take), cancel,
                )
            except PlaybackStopped:
                if info["native"]:
                    send_event(stage="stopping", native=True)
                    port.write(b"!")
                    _receive(port, ("SPX_STOPPED stream", "SPX_RESULT stream "), 8,
                             f"等待 {board.upper()} 停止")
                    if _current_voice(port, board=board, controls=True) != voice:
                        raise RuntimeError("停播后音色核验失败。")
                else:
                    send_event(stage="stopping")
                    _interrupt(port, board, voice, volume)
                raise
            _check_cancel(cancel)
            row = _result(result, voice)
            for name, expected in zip(("tempo", "pitch", "intonation"), controls, strict=True):
                if _number(result, name) != expected:
                    raise RuntimeError("设备返回的语速或语调与设置不一致，已停止重复播放。")
                row[name] = expected
            row["f0_hz"] = _number(result, "f0_mhz") / 1000
            row["spread_cents"] = _number(result, "spread_cents")
            results.append(row)
    return results
