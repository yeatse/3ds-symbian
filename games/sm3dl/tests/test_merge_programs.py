import struct

import pytest

import merge_programs as mp


def program(vertex, fragment, flags=3, state=0):
    return vertex, fragment, flags, bytes([state]) * mp.STATE_SIZE


def key(name, place, data=b"\0"):
    return name.ljust(16, b"\0"), place, data * (mp.KEY_SIZE - 20)


def test_round_trip_shares_stages():
    programs = [program(b"v1", b"f1"), program(b"v1", b"f2", 0x10001, 7)]
    whole = mp.ProgramList(programs, 5, [key(b"k", 1)], [b"m" * mp.MATERIAL_SIZE], [(7, 1)])
    data = mp.encode(whole, b"0.1.4")
    assert mp.decode(data) == whole
    assert data.count(b"v1") == 1


def test_damage_is_reported():
    data = bytearray(mp.encode(mp.ProgramList([program(b"v", b"f")]), b"x"))
    data[10] ^= 1
    with pytest.raises(ValueError):
        mp.decode(bytes(data))


def test_merge_puts_common_programs_first():
    a, b, c = (program(name, b"f") for name in (b"a", b"b", b"c"))
    again = program(b"b", b"f", state=9)
    lists = [mp.ProgramList([a, b], uses=[(1, 0), (1, 1)]),
             mp.ProgramList([again, c], uses=[(1, 0), (2, 1)])]
    merged = mp.merge(lists)
    assert merged.programs == [b, a, c]
    assert merged.uses == [(1, 1), (1, 0), (2, 2)]


def test_merged_keys_follow_their_program():
    a, b = program(b"a", b"f"), program(b"b", b"f")
    lists = [mp.ProgramList([a], 5, [key(b"1", 0)]),
             mp.ProgramList([b, a], 5, [key(b"2", 0), key(b"1", 1)])]
    assert mp.merge(lists).keys == [key(b"1", 0), key(b"2", 1)]
    lists[1].keys[1] = key(b"1", 0)
    with pytest.raises(ValueError):
        mp.merge(lists)


def test_lists_of_two_generators_do_not_mix():
    with pytest.raises(ValueError):
        mp.merge([mp.ProgramList([], 1), mp.ProgramList([], 2)])


def test_matches_the_runtime_checksum():
    data = mp.encode(mp.ProgramList([]), b"x")
    assert struct.unpack("<I", data[-4:])[0] == mp.checksum(data[:-4])
