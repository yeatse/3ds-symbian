import binascii
import struct

import pytest

from phone_heap import HEAP_MAX, stage


@pytest.mark.parametrize("previous", [1 << 20, 8 << 20])
def test_heap_header(previous):
    header = bytearray(156)
    struct.pack_into("<I", header, 0, 0x1000007A)
    struct.pack_into("<4sI", header, 16, b"EPOC", 0xC90FDAA2)
    struct.pack_into("<I", header, 60, previous)
    struct.pack_into("<I", header, 100, 156)
    crc = binascii.crc32(header, 0xFFFFFFFF) ^ 0xFFFFFFFF
    struct.pack_into("<I", header, 20, crc)
    original = bytes(header) + b"payload"
    assert HEAP_MAX == 128 << 20
    result = stage(original)
    assert struct.unpack_from("<I", result, 60)[0] == HEAP_MAX
    assert result[:20] == original[:20]
    assert result[24:60] == original[24:60]
    assert result[64:] == original[64:]
    assert stage(result) == result
    header[48] ^= 1
    with pytest.raises(ValueError, match="checksum"):
        stage(header)
