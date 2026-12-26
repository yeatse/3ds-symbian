import struct

import pytest

import merge_programs as mp


def program(vertex, fragment, flags=3, state=0):
    return vertex, fragment, flags, bytes([state]) * mp.STATE_SIZE


def test_round_trip_shares_stages():
    programs = [program(b"v1", b"f1"), program(b"v1", b"f2", 0x10001, 7)]
    data = mp.encode(programs, b"0.1.4")
    assert mp.decode(data) == programs
    assert data.count(b"v1") == 1


def test_damage_is_reported():
    data = bytearray(mp.encode([program(b"v", b"f")], b"x"))
    data[10] ^= 1
    with pytest.raises(ValueError):
        mp.decode(bytes(data))


def test_merge_puts_the_first_list_and_common_programs_first():
    a, b, c, d = (program(name, b"f") for name in (b"a", b"b", b"c", b"d"))
    again = program(b"d", b"f", state=9)
    assert mp.merge([[a], [b, d], [again, c]]) == [a, d, b, c]


def test_matches_the_runtime_checksum():
    data = mp.encode([], b"x")
    assert struct.unpack("<I", data[-4:])[0] == mp.checksum(data[:-4])
