import pytest

import phone_sis as sis


@pytest.fixture
def package():
    parts = {
        14: sis.field(9, sis.word(0xE56EBA06)),
        16: sis.array(33),
        15: sis.array(11, [sis.word(1)]),
        17: sis.prerequisites({}),
        19: sis.array(20),
        28: sis.array(24) + sis.array(13) + sis.array(26),
        40: sis.word(0),
    }
    return sis.assemble(parts, b"test")


def test_targets(package):
    out = sis.add_targets(package)
    sis.verify(out, package)
    parts, data = sis.unpack(out, sis.TARGETS)
    assert data == b"test"
    targets, deps = sis.fields(parts[17], 2, 2)
    assert deps == sis.word(18)
    assert targets[:4] == sis.word(18)
    rest = targets[4:]
    for uid in (0x20022E6D, 0x2003A678, 0x2003AB64):
        length = int.from_bytes(rest[:4], "little")
        identity, version, names = sis.fields(rest[4 : 4 + length], 9, 5, 2)
        assert identity == sis.word(uid)
        assert version == sis.field(4, bytes(12))
        assert names[:4] == sis.word(1)
        rest = rest[4 + length :]
    assert not rest
    with pytest.raises(ValueError):
        sis.add_targets(out)


def test_tampering(package):
    out = sis.add_targets(package)
    parts, data = sis.unpack(out, sis.TARGETS)
    with pytest.raises(ValueError, match="original"):
        sis.verify(sis.assemble(parts, data + b"!"), package)
    parts[17] = sis.prerequisites({0x2003AB64: "Nokia"})
    with pytest.raises(ValueError, match="target"):
        sis.verify(sis.assemble(parts, data), package)


@pytest.mark.parametrize("offset", [0, 12, 20, 32, 44, 67, -1])
def test_corrupt_input(package, offset):
    damaged = bytearray(package)
    damaged[offset] ^= 1
    with pytest.raises(ValueError):
        sis.unpack(bytes(damaged))


def test_trailing_or_truncated(package):
    for data in (package + b"x", package[:-1], package[:20]):
        with pytest.raises(ValueError):
            sis.unpack(data)
