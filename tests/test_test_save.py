import struct

import pytest

from test_save import CHECKSUM, SIZE, checksum, crc16, make


def base_save() -> bytes:
    data = bytearray(SIZE)
    data[0x30:0x36] = b"ZELDAZ"
    struct.pack_into("<i", data, 0x04, 1)
    struct.pack_into("<H", data, 0x7E, 0x34)
    struct.pack_into("<H", data, CHECKSUM, checksum(data))
    return bytes(data)


def test_crc16_arc_check_value():
    assert crc16(b"123456789") == 0xBB3D


def test_make_sets_scene_age_hearts_and_checksum():
    result = make(base_save(), 0x03, True, hearts=10)
    assert struct.unpack_from("<H", result, 0x7E)[0] == 0x03
    assert struct.unpack_from("<i", result, 0x04)[0] == 0
    assert struct.unpack_from("<hh", result, 0x42) == (160, 160)
    assert struct.unpack_from("<H", result, CHECKSUM)[0] == checksum(result)


def test_make_rejects_bad_checksum():
    data = bytearray(base_save())
    data[0x100] ^= 1
    with pytest.raises(ValueError):
        make(bytes(data), 0x03, True)
