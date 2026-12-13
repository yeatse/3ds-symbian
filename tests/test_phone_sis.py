import subprocess

import pytest

import phone_sis as sis


@pytest.fixture(scope="module")
def identity(tmp_path_factory):
    path = tmp_path_factory.mktemp("identity")
    key = path / "test.key"
    cert = path / "test.cer"
    sis.openssl(
        "req",
        "-x509",
        "-nodes",
        "-newkey",
        "rsa:2048",
        "-days",
        "1",
        "-subj",
        "/CN=Packaging test",
        "-keyout",
        key,
        "-out",
        cert,
    )
    return key, cert


@pytest.fixture
def package():
    parts = {
        14: sis.field(9, sis.word(sis.UID)),
        16: sis.array(33),
        15: sis.array(11, [sis.word(1)]),
        17: sis.prerequisites({}),
        19: sis.array(20),
        28: sis.array(24) + sis.array(13) + sis.array(26),
        40: sis.word(0),
    }
    return sis.assemble(parts, b"test")


def test_targets_and_signature(package, identity):
    key, cert = identity
    signed = sis.sign(package, key, cert)
    sis.verify(signed, package, cert)
    parts, data = sis.unpack(signed, signed=True)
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
        sis.sign(signed, key, cert)


def test_tampering(package, identity):
    key, cert = identity
    signed = sis.sign(package, key, cert)
    parts, data = sis.unpack(signed, signed=True)
    with pytest.raises(ValueError, match="original"):
        sis.verify(sis.assemble(parts, data + b"!"), package, cert)
    parts[17] = sis.prerequisites({0x2003AB64: "Nokia"})
    with pytest.raises(ValueError, match="target"):
        sis.verify(sis.assemble(parts, data), package, cert)
    parts[17] = sis.prerequisites(sis.TARGETS)
    sigs, chain = sis.fields(parts[39], 2, 22)
    sigs = sigs[:-1] + bytes([sigs[-1] ^ 1])
    parts[39] = sis.field(2, sigs) + sis.field(22, chain)
    with pytest.raises(subprocess.CalledProcessError):
        sis.verify(sis.assemble(parts, data), package, cert)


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
