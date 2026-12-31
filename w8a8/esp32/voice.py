"""Validate the four released W8A8 voices before binding them to the device."""
import hashlib
import json
from pathlib import Path
import sys
import zlib

voices, phones, directory, header = map(Path, sys.argv[1:])
if hashlib.sha256(phones.read_bytes()).hexdigest() != "49b7fd953d469fb5aeadec00db84c83ba38d132dbaf3c29ca3dbd1b4fc98b521":
    raise SystemExit("Unexpected phone inventory")
metadata = json.loads(voices.read_text())
out = """#pragma once
#include <cstdint>
struct VoiceSpec {
    const char *name;
    unsigned bytes;
    uint32_t crc;
    float zh, en;
};
constexpr VoiceSpec kVoices[] = {
"""
for name in ('K01', 'E06', 'E01', 'TW02'):
    data = (directory / (name + '.w8a8.bin')).read_bytes()
    if not (len(data) <= 0x580000 and data.startswith(b'TVQ1') and
            hashlib.sha256(data).hexdigest() == metadata[name]['w8a8_sha256']):
        raise SystemExit(f"Expected the release W8A8 weights for {name}")
    meta = metadata[name]
    out += f'    {{"{name}", {len(data)}, 0x{zlib.crc32(data):08x}u, {meta["zh"]}f, {meta["en"]}f}},\n'
    print('SPX TTS Mini W8A8', name, len(data), hex(zlib.crc32(data)))
header.write_text(out + "};\n", encoding="ascii")
