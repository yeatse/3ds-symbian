#!/usr/bin/env python3
"""Add RM-807 targets to the SDK's unsigned OoT3D SIS, then sign and check."""

import argparse
import binascii
import hashlib
import struct
import subprocess
import tempfile
from pathlib import Path

UID = 0xE56EBA06
TARGETS = {
    0x20022E6D: "Symbian^3",
    0x2003A678: "Symbian Belle",
    0x2003AB64: "Nokia 808 PureView",
}
RSA_SHA1 = "1.2.840.113549.1.1.5"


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


def header():
    uids = word(0x10201A7A) + word(0) + word(UID)
    return uids + crc(uids[::2]) + crc(uids[1::2])


def unpack(package, signed=False):
    """Reject any change to the SDK's expected controller layout."""
    if package[:16] != header():
        raise ValueError("Wrong SIS UID or UID checksum")
    (contents,) = fields(package[16:], 12)
    cc, dc, compressed, payload = fields(contents, 34, 35, 3, 30)
    if cc != crc(field(3, compressed)) or dc != crc(field(30, payload)):
        raise ValueError("Bad SIS checksum")
    if compressed[:12] != struct.pack("<IQ", 0, len(compressed[12:])):
        raise ValueError("Expected uncompressed SDK controller")
    (controller,) = fields(compressed[12:], 13)
    order = [14, 16, 15, 17, 19, 28] + ([39] if signed else []) + [40]
    parts = dict(zip(order, fields(controller, *order), strict=True))
    if not parts[14].startswith(field(9, word(UID))) or parts[40] != word(0):
        raise ValueError("Unexpected package identity or data index")
    if parts[17] != prerequisites(TARGETS if signed else {}):
        raise ValueError("Unexpected target devices or dependencies")
    return parts, payload


def prefix(parts):
    return b"".join(field(i, parts[i]) for i in (14, 16, 15, 17, 19, 28))


def assemble(parts, payload):
    body = prefix(parts)
    if 39 in parts:
        body += field(39, parts[39])
    controller = field(13, body + field(40, parts[40]))
    packed = field(3, struct.pack("<IQ", 0, len(controller)) + controller)
    data = field(30, payload)
    checks = field(34, crc(packed)) + field(35, crc(data))
    return header() + field(12, checks + packed + data)


def openssl(*args, data=b""):
    return subprocess.run(
        ["openssl", *args], input=data, stdout=subprocess.PIPE, check=True
    ).stdout


def algorithm():
    return field(38, field(1, RSA_SHA1.encode("utf-16le")))


def sign(unsigned, key, cert):
    """Cover the controller from SISInfo through SISInstallBlock."""
    parts, payload = unpack(unsigned)
    parts[17] = prerequisites(TARGETS)
    signature = openssl("dgst", "-sha1", "-sign", key, data=prefix(parts))
    der = openssl("x509", "-in", cert, "-outform", "der")
    parts[39] = array(36, [algorithm() + field(37, signature)]) + field(
        22, field(37, der)
    )
    return assemble(parts, payload)


def verify(signed, unsigned, cert):
    """Check the actual signed fields against the unsigned SDK artifact."""
    parts, payload = unpack(signed, signed=True)
    signatures, chain = fields(parts.pop(39), 2, 22)
    parts[17] = prerequisites({})
    if assemble(parts, payload) != unsigned:
        raise ValueError("Package differs from original SDK input")
    parts[17] = prerequisites(TARGETS)
    (der,) = fields(chain, 37)
    if der != openssl("x509", "-in", cert, "-outform", "der"):
        raise ValueError("Wrong signer")
    (record,) = fields(signatures, 36)
    algo, signature = fields(record, 38, 37)
    if field(38, algo) != algorithm():
        raise ValueError("Wrong SIS signature algorithm")
    with tempfile.TemporaryDirectory() as tmp:
        pub = Path(tmp) / "pub.pem"
        sig = Path(tmp) / "signature"
        pub.write_bytes(
            openssl("x509", "-inform", "der", "-pubkey", "-noout", data=der)
        )
        sig.write_bytes(signature)
        openssl(
            "dgst",
            "-sha1",
            "-verify",
            pub,
            "-signature",
            sig,
            data=prefix(parts),
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("unsigned", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--identity", type=Path, required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    unsigned = args.unsigned.read_bytes()
    cert = args.identity / "signing.cer"
    if not args.verify_only:
        signed = sign(unsigned, args.identity / "signing.key", cert)
        verify(signed, unsigned, cert)
        with args.output.open("xb") as out:
            out.write(signed)
    signed = args.output.read_bytes()
    verify(signed, unsigned, cert)
    for uid, name in TARGETS.items():
        print(f"Target 0x{uid:08X} {name}")
    print(f"{hashlib.sha256(signed).hexdigest()}  {args.output}")


if __name__ == "__main__":
    main()
