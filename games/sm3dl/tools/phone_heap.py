#!/usr/bin/env python3
"""Stage a checked EKA2 EXE with the requested application heap limit."""

import argparse
import binascii
import struct
from pathlib import Path

HEAP_MAX = 128 * 1024 * 1024


def stage(data: bytes) -> bytes:
    """Adjust only the heap maximum and header checksum of a local EXE."""
    if (
        len(data) < 156
        or data[16:20] != b"EPOC"
        or struct.unpack_from("<I", data)[0] != 0x1000007A
        or struct.unpack_from("<I", data, 100)[0] != 156
        or struct.unpack_from("<I", data, 60)[0] not in (1 << 20, 8 << 20, HEAP_MAX)
    ):
        raise ValueError("Unexpected application image")
    header = bytearray(data[:156])
    old = struct.unpack_from("<I", header, 20)[0]
    struct.pack_into("<I", header, 20, 0xC90FDAA2)
    if binascii.crc32(header, 0xFFFFFFFF) ^ 0xFFFFFFFF != old:
        raise ValueError("Invalid header checksum")
    struct.pack_into("<I", header, 60, HEAP_MAX)
    crc = binascii.crc32(header, 0xFFFFFFFF) ^ 0xFFFFFFFF
    struct.pack_into("<I", header, 20, crc)
    return bytes(header) + data[156:]


def main():
    from symbian.e32.images import inspect_image

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    before = inspect_image(args.source)
    data = stage(args.source.read_bytes())
    args.destination.write_bytes(data)
    after = inspect_image(args.destination)
    if after != dict(before, header_crc=after["header_crc"]):
        raise ValueError("Unexpected E32 metadata change")
    print(f"Verified application heap maximum {HEAP_MAX} bytes")


if __name__ == "__main__":
    main()
