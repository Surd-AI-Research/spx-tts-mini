"""Opt-in, application-only upgrade for a known dual-voice ESP32-S3.

Only server startup can supply an image, baseline or port. The normal four-voice
path does not import esptool, enter the bootloader or need a flash backup.
"""

import argparse
from contextlib import contextmanager
from dataclasses import dataclass
import fcntl
import hashlib
import io
import logging
import os
from pathlib import Path
import re
import struct
import tempfile
import threading
import time

import board

_FLASH = 0x1000000
_START, _END = 0x10000, 0x500000
_BACKUPS = Path.home() / ".local/share/spx-tts-mini/backups"
_LOCK = threading.Lock()
_NOT_ALLOWED = "仅允许在指定的 S3 上点击 E01 或 TW02 进行升级。"
_CHECK = "未通过 S3 升级检查，未写入固件。请检查设备和本机升级文件。"
_BACKUP = "S3 原固件备份或校验失败，未写入固件。请保持连接并检查升级日志。"
_WRITE = "S3 升级未通过校验。请保持 USB 连接，保留备份，检查升级日志。"
_BOOT = "S3 写入已校验，尚未收到新版固件确认。请重新连接设备后刷新。"


@dataclass(frozen=True)
class _Plan:
    image: Path
    digest: str
    baseline: str
    port: Path
    mac: bytes

    @property
    def prefix(self):
        return "s3-" + hashlib.sha256(self.mac + self.baseline.encode()).hexdigest()[:24] + "-"


_plan = None
_quad = True
_active = None


def _require(ok):
    if not ok:
        raise ValueError(_CHECK)


def _usb_mac(port):
    from serial.tools.list_ports import comports

    target = port.resolve(strict=True)
    _require(target.is_char_device() and any(d["id"] == "s3" for d in board.devices()))
    matches = [p for p in comports() if Path(p.device) == target]
    _require(len(matches) == 1 and (matches[0].vid, matches[0].pid) == (0x303A, 0x1001))
    serial = (matches[0].serial_number or "").replace(":", "")
    _require(re.fullmatch(r"[0-9a-fA-F]{12}", serial))
    return bytes.fromhex(serial)


def _read(path):
    _require(not path.is_symlink() and path.is_file() and path.stat().st_size == _FLASH)
    data = path.read_bytes()
    _require(len(data) == _FLASH)
    return data


def _check_image(data, *, quad=True):
    import esptool

    # Compare the entire partition table, including flags, checksum and padding.
    entries = [
        (1, 2, 0x9000, 0x6000, b"nvs"),
        (1, 1, 0xF000, 0x1000, b"phy_init"),
        (0, 0, _START, _END - _START, b"factory"),
        (1, 0x40, _END, 0x580000, b"K01"),
        (1, 0x41, 0xA80000, 0x580000, b"E06"),
    ]
    table = b"".join(struct.pack("<HBBII16sI", 0x50AA, *row, 0) for row in entries)
    table += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(table, usedforsecurity=False).digest()
    _require(data[0x8000:0x9000] == table.ljust(4096, b"\xff"))
    for _, _, start, size, name in entries[-2:]:
        _require(data[start:start + size] == board.voice_data(name.decode()).ljust(size, b"\xff"))

    app = data[_START:_END]
    for part in (data[:0x8000], app):
        image = esptool.bin_image.ESP32S3FirmwareImage(io.BytesIO(part))
        _require((image.chip_id, image.flash_mode, image.flash_size_freq) == (9, 2, 0x4F)
                 and (image.min_rev, image.min_rev_full, image.max_rev_full) == (0, 0, 99)
                 and image.append_digest and image.stored_digest == image.calc_digest
                 and image.checksum == image.calculate_checksum()
                 and not part[image.data_length + 32:].strip(b"\xff"))
    _require(app[80:112].rstrip(b"\x00") == b"spx_tts_mini")
    features = (b"SPX_READY ", b"w8a8=1", b"prosody=1")
    if quad:
        features += (b"voices=K01,E06,E01,TW02 ", b"SPX_UPLOAD ", b"upload=1", b"stop=1")
    else:
        features += (b"voices=K01,E06 ",)
    _require(all(feature in app for feature in features))


def _started(plan):
    return next(_BACKUPS.glob(plan.prefix + "*/write-started"), None)


def configure(image_path=None, baseline=None):
    """Call after board.configure. Pin the complete merged image and USB identity."""
    global _plan, _quad
    _plan, _quad = None, True
    if image_path is None and baseline is None:
        return
    if image_path is None or not re.fullmatch(r"[0-9a-fA-F]{64}", baseline or ""):
        raise ValueError("Provide --s3-image and --s3-baseline together with a full flash SHA-256.")
    try:
        import esptool
        _require(esptool.__version__ == "4.14.0")
    except (ImportError, ValueError) as error:
        raise ValueError("The optional S3 upgrade requires esptool==4.14.0.") from error
    path = Path(image_path).absolute()
    data = _read(path)
    try:
        _check_image(data)
    except Exception as error:
        raise ValueError("Check the merged S3 image, partition layout and local K01/E06 weights.") from error
    port = board.device_path("s3")
    plan = _Plan(path, hashlib.sha256(data).hexdigest(), baseline.lower(), port, _usb_mac(port))
    _require(plan.baseline != plan.digest)
    started = _started(plan)
    _quad = bool(started and started.with_name("boot-confirmed").is_file())
    _plan = plan


def validate(device, voice):
    if _plan is None or device != "s3" or voice not in ("E01", "TW02"):
        raise ValueError(_NOT_ALLOWED)


def device_list():
    devices = board.devices()
    for row in devices:
        if row["id"] == "s3":
            row.update(quad=_quad, upgradeable=not _quad and _plan is not None and not _started(_plan))
    return dict(devices=devices, s3Update=_active)


def _profile(plan):
    _require(board.device_path("s3") == plan.port and _usb_mac(plan.port) == plan.mac)
    with board._connection("s3") as (port, family):
        _require(family == "s3")
        return board._profile(port, family, True)[2]


def _identity(chip, plan):
    _require(chip.CHIP_NAME == "ESP32-S3" and not chip.secure_download_mode
             and bytes(chip.read_mac()) == plan.mac and 0 <= chip.get_chip_revision() <= 99
             and not chip.get_secure_boot_enabled() and not chip.get_flash_encryption_enabled())


@contextmanager
def _loader(plan):
    import esptool

    _require(_usb_mac(plan.port) == plan.mac)
    target = plan.port.resolve(strict=True)
    rom = esptool.get_default_connected_device([str(target)], port=str(target), chip="esp32s3",
                                                connect_attempts=4, initial_baud=115200)
    chip = rom
    try:
        _require(os.fstat(rom._port.fileno()).st_rdev == target.stat().st_rdev)
        _identity(rom, plan)
        chip = rom.run_stub()
        chip.change_baud(921600)
        _require(chip.flash_id() >> 16 == 0x18)  # 16 MiB
        chip.flash_set_parameters(_FLASH)
        yield chip
    finally:
        try:
            chip.hard_reset()
        finally:
            rom._port.close()


def _verify(chip, data):
    # ESP's built-in verification command reports MD5 for a region of flash.
    _require(chip.flash_md5sum(0, _FLASH) == hashlib.md5(data, usedforsecurity=False).hexdigest())


def _sync(path):
    fd = os.open(path, os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def _save(path, data):
    with path.open("xb") as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    _sync(path.parent)


def _write(chip, data):
    import esptool

    app = io.BytesIO(data[_START:_END])
    app.name = "application.bin"
    chip.WRITE_FLASH_ATTEMPTS = 1  # Never reconnect to retry a write.
    esptool.cmds.write_flash(chip, argparse.Namespace(
        addr_filename=[(_START, app)], chip="esp32s3", flash_mode="keep", flash_freq="keep",
        flash_size="keep", force=False, no_stub=False, compress=True, no_compress=False,
        erase_all=False, encrypt=False, encrypt_files=None, ignore_flash_encryption_efuse_setting=False))


def _upgrade(plan, phase):
    error = _CHECK
    percent = 0

    def progress(received, total):
        nonlocal percent
        current = received * 100 // total
        if current > percent:
            percent = current
            phase("backup", percent=percent)

    try:
        data = _read(plan.image)
        _require(hashlib.sha256(data).hexdigest() == plan.digest)
        _BACKUPS.mkdir(mode=0o700, parents=True, exist_ok=True)
        with (_BACKUPS / ".lock").open("a") as guard, board._BUSY:
            fcntl.flock(guard, fcntl.LOCK_EX | fcntl.LOCK_NB)
            _require(not _started(plan))
            with _loader(plan) as chip:
                error = _BACKUP
                phase("backup", percent=0)
                previous = chip.read_flash(0, _FLASH, progress)
                _require(len(previous) == _FLASH and hashlib.sha256(previous).hexdigest() == plan.baseline)
                folder = Path(tempfile.mkdtemp(prefix=plan.prefix, dir=_BACKUPS))
                _sync(_BACKUPS)
                print(f"S3 backup: {folder}", flush=True)
                _save(folder / "previous.bin", previous)
                _save(folder / "SHA256SUMS", f"{plan.baseline}  previous.bin\n".encode())
                phase("verify")
                _require(_read(folder / "previous.bin") == previous)
                _verify(chip, previous)
                error = _CHECK
                _require(previous[:_START] == data[:_START] and previous[_END:] == data[_END:])
                _check_image(previous, quad=False)
                _identity(chip, plan)
                _require(chip.flash_id() >> 16 == 0x18)
                _save(folder / "write-started", (plan.digest + "\n").encode())
                error = _WRITE
                phase("write")
                _write(chip, data)
                _verify(chip, data)
            error = _BOOT
            phase("restart")
            deadline = time.monotonic() + 24
            while time.monotonic() < deadline:
                time.sleep(0.5)
                try:
                    if _profile(plan):
                        break
                except (OSError, RuntimeError, ValueError):
                    pass
            else:
                raise RuntimeError(_BOOT)
            _save(folder / "boot-confirmed", (plan.digest + "\n").encode())
    except Exception as cause:
        logging.exception("S3 upgrade failed")
        raise RuntimeError(error) from cause


def select(device, voice, notify):
    """Called only by the explicit upgrade action, under the server's shared USB lock."""
    global _active, _quad
    validate(device, voice)
    if not _LOCK.acquire(blocking=False):
        raise RuntimeError("设备正忙，请稍后重试。")

    def send(**event):
        global _active
        _active = event
        try:
            notify(**event)
        except (OSError, ValueError):
            pass  # A disconnected browser must not interrupt a flash operation.

    def phase(name, **info):
        send(stage="upgrade", phase=name, voice=voice, **info)

    try:
        phase("check")
        board.voice_data(voice)
        if not _profile(_plan):
            _upgrade(_plan, phase)
        _quad = True
        phase("ready")
        return board.select_voice(device, voice, notify=send)
    finally:
        _active = None
        _LOCK.release()
