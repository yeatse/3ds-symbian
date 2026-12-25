#!/usr/bin/env python3
"""Add RM-807 targets to the SDK's unsigned SIS and check the result.

The package stays unsigned: SwEvent is not a user capability, so the phone
must accept unsigned packages anyway.
"""

import argparse
import binascii
import hashlib
import struct
from pathlib import Path

TARGETS = {
    0x20022E6D: "Symbian^3",
    0x2003A678: "Symbian Belle",
    0x2003AB64: "Nokia 808 PureView",
}


def word(n):
    return struct.pack("<I", n)


def field(kind, data):
    return word(kind) + word(len(data)) + data + bytes(-len(data) % 4)


def array(kind, items=()):
    return field(2, word(kind) + b"".join(field(kind, x)[4:] for x in items))


def fields(data, *order):
    """Read exactly the expected small, four-byte-aligned SIS fields."""
    pos = 0
    result = []
    for expected in order:
        if len(data) - pos < 8:
            raise ValueError("Truncated SIS field")
        kind, size = struct.unpack_from("<II", data, pos)
        pos += 8
        end = pos + size
        aligned = end + (-size % 4)
        if kind != expected or aligned > len(data) or any(data[end:aligned]):
            raise ValueError(f"Invalid SIS field, expected {expected}")
        result.append(data[pos:end])
        pos = aligned
    if pos != len(data):
        raise ValueError("Extra SIS data or existing signature")
    return result


def prerequisites(targets):
    dependencies = [
        field(9, word(uid))
        + field(5, field(4, bytes(12)))
        + array(1, [name.encode("utf-16le")])
        for uid, name in targets.items()
    ]
    return array(18, dependencies) + array(18)


def crc(data):
    return struct.pack("<H", binascii.crc_hqx(data, 0))


def header(uid):
    uids = word(0x10201A7A) + word(0) + uid
    return uids + crc(uids[::2]) + crc(uids[1::2])


def unpack(package, targets=None):
    """Reject any change to the SDK's expected controller layout."""
    uid = package[8:12]
    if package[:16] != header(uid):
        raise ValueError("Wrong SIS UID or UID checksum")
    (contents,) = fields(package[16:], 12)
    cc, dc, compressed, payload = fields(contents, 34, 35, 3, 30)
    if cc != crc(field(3, compressed)) or dc != crc(field(30, payload)):
        raise ValueError("Bad SIS checksum")
    if compressed[:12] != struct.pack("<IQ", 0, len(compressed[12:])):
        raise ValueError("Expected uncompressed SDK controller")
    (controller,) = fields(compressed[12:], 13)
    order = [14, 16, 15, 17, 19, 28, 40]
    parts = dict(zip(order, fields(controller, *order), strict=True))
    if not parts[14].startswith(field(9, uid)) or parts[40] != word(0):
        raise ValueError("Unexpected package identity or data index")
    if parts[17] != prerequisites(targets or {}):
        raise ValueError("Unexpected target devices or dependencies")
    return parts, payload


def assemble(parts, payload):
    body = b"".join(field(i, parts[i]) for i in (14, 16, 15, 17, 19, 28, 40))
    controller = field(13, body)
    packed = field(3, struct.pack("<IQ", 0, len(controller)) + controller)
    data = field(30, payload)
    checks = field(34, crc(packed)) + field(35, crc(data))
    return header(parts[14][8:12]) + field(12, checks + packed + data)


def add_targets(unsigned):
    parts, payload = unpack(unsigned)
    parts[17] = prerequisites(TARGETS)
    return assemble(parts, payload)


def verify(package, unsigned):
    """Check the written package against the SDK artifact it came from."""
    parts, payload = unpack(package, TARGETS)
    parts[17] = prerequisites({})
    if assemble(parts, payload) != unsigned:
        raise ValueError("Package differs from original SDK input")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("unsigned", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--uid", type=lambda x: int(x, 0), required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    unsigned = args.unsigned.read_bytes()
    if unsigned[8:12] != word(args.uid):
        raise SystemExit("the package belongs to another application")
    if not args.verify_only:
        with args.output.open("xb") as out:
            out.write(add_targets(unsigned))
    package = args.output.read_bytes()
    verify(package, unsigned)
    for uid, name in TARGETS.items():
        print(f"Target 0x{uid:08X} {name}")
    print(f"{hashlib.sha256(package).hexdigest()}  {args.output}")


if __name__ == "__main__":
    main()
