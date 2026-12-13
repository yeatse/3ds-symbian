import hashlib
import json

import pytest

from gpu_limits import report, reuse, synthetic


def test_access_modes():
    for kind in ("float", "vec2", "vec3", "vec4"):
        vs = synthetic("attribute", 17, kind)
        assert vs.count("u[int(v0.x)") == 17
        assert "gl_Position = s;" in vs
    assert synthetic("cached", 18).count("u[int") == 1
    assert synthetic("repeat", 18).count("u[int(v0.x) + 0]") == 18
    assert "u[127]" in synthetic("static", 128, size=128)
    with pytest.raises(ValueError):
        reuse("void main(){}")


def test_controls(capsys):
    data = json.dumps([
        dict(id=i, group="repeat", n=i, sha256="same") for i in (1, 2)
    ]).encode()
    tag = int(hashlib.sha256(data).hexdigest()[:7], 16)
    log = (
        f"limits_id {tag}\nVideoCore IV HW 7937\ntotal 2\n"
        "case 1\nresult 0\ncase 2\nresult 3\nfailures 1\ncomplete 2\nPASS 0"
    )
    report(data, log)
    out = capsys.readouterr().out
    assert "Inconsistent duplicate" in out
    assert "failed stage 3 [2]" in out
    with pytest.raises(ValueError):
        report(data, log, simulator=True)
    with pytest.raises(ValueError):
        report(data, log.replace("PASS 0", ""))
