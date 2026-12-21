"""Tiny WAV reader / writer (PCM 16/24/32 and float 32) using only numpy."""
import struct

import numpy as np


def read_wav(path):
    d = open(path, "rb").read()
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        raise ValueError(f"not a WAV file: {path}")
    i, fmt = 12, None
    while i + 8 <= len(d):
        cid, sz = d[i:i + 4], struct.unpack("<I", d[i + 4:i + 8])[0]
        if cid == b"fmt ":
            tag, ch, sr, _, _, bits = struct.unpack("<HHIIHH", d[i + 8:i + 24])
            if tag == 0xFFFE:
                tag = struct.unpack("<H", d[i + 32:i + 34])[0]
            fmt = (tag, ch, sr, bits)
        elif cid == b"data":
            tag, ch, sr, bits = fmt
            raw = d[i + 8:i + 8 + sz]
            if tag == 3 and bits == 32:
                x = np.frombuffer(raw, "<f4")
            elif tag == 1 and bits == 16:
                x = np.frombuffer(raw, "<i2") / 32768.0
            elif tag == 1 and bits == 24:
                b = np.frombuffer(raw, np.uint8).reshape(-1, 3).astype(np.int32)
                v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
                x = np.where(v >= 1 << 23, v - (1 << 24), v) / float(1 << 23)
            elif tag == 1 and bits == 32:
                x = np.frombuffer(raw, "<i4") / 2147483648.0
            else:
                raise ValueError("unsupported WAV format")
            return x.reshape(-1, ch).T.astype(np.float64), sr
        i += 8 + sz + (sz & 1)
    raise ValueError("no data chunk")


def write_wav(path, x, sr):
    x = np.atleast_2d(np.asarray(x, np.float32))
    data = x.T.astype("<f4").tobytes()
    ch = x.shape[0]
    hdr = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE"
    hdr += b"fmt " + struct.pack("<IHHIIHH", 16, 3, ch, sr, sr * 4 * ch, 4 * ch, 32)
    hdr += b"data" + struct.pack("<I", len(data))
    open(path, "wb").write(hdr + data)
