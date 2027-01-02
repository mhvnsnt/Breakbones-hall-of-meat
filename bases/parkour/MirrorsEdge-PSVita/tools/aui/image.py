"""AUI1 container. The content hash covers both the metadata and GXM data."""

import hashlib
import json
import struct
import tempfile
from pathlib import Path

from .atlas import encode_page


HEADER = struct.Struct("<4sHHII32s")
VERSION = 1


class ImageBuilder:
    def __init__(self):
        self.payload = bytearray()

    def add_pages(self, images, adapter):
        pages = []
        for image in images:
            fmt, pixels = encode_page(image, adapter)
            pages.append({"format": fmt, "width": image.width, "height": image.height,
                          "offset": len(self.payload), "bytes": len(pixels)})
            self.payload.extend(pixels)
        return pages

    def write(self, output, manifest):
        metadata = json.dumps(manifest, sort_keys=True, ensure_ascii=False,
                              separators=(",", ":"), allow_nan=False).encode("utf-8")
        digest = hashlib.sha256(metadata)
        digest.update(self.payload)
        header = HEADER.pack(b"AUI1", VERSION, HEADER.size, len(metadata), len(self.payload),
                             digest.digest())
        path = None
        try:
            with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as out:
                path = Path(out.name)
                out.write(header)
                out.write(metadata)
                out.write(self.payload)
            path.replace(output)
        finally:
            if path is not None:
                path.unlink(missing_ok=True)
        return digest.hexdigest()


def read(path):
    data = path.read_bytes()
    if len(data) < HEADER.size:
        raise ValueError("truncated AUI1 header")
    magic, version, offset, metadata, pixels, hash_bytes = HEADER.unpack_from(data)
    if (magic, version, offset) != (b"AUI1", VERSION, HEADER.size):
        raise ValueError("unsupported AUI1 header")
    payload = data[offset:]
    if len(payload) != metadata + pixels or hashlib.sha256(payload).digest() != hash_bytes:
        raise ValueError("AUI1 content hash or length mismatch")
    return json.loads(payload[:metadata]), memoryview(payload)[metadata:]
