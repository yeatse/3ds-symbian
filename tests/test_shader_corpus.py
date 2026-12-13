from pathlib import Path

import pytest

from shader_corpus import collect


def test_pairs(tmp_path: Path):
    old = tmp_path / "old"
    old.mkdir()
    for d in (tmp_path, old):
        (d / "a.vert").write_text("attribute vec4 v0; c[20 + a0.x]")
        (d / "a.frag").write_text("fragment")
    (old / "b.vert").write_text("other")
    with pytest.raises(ValueError, match="incomplete"):
        list(collect([tmp_path, old]))
    (old / "b.frag").write_text("fragment")
    rows = list(collect([tmp_path, old]))
    assert [r[0]["current"] for r in rows] == [True, False]
    assert rows[0][0]["indexed"] == 1
    assert rows[0][0]["attributes"] == 1


def test_batch_results(tmp_path):
    from shader_preflight import budget, results

    rows = [{"id": 1, "sha256": "a"}, {"id": 2, "sha256": "b"}]
    log = "total 2\ncase 1\nresult 0\ncase 2\nresult 3\nfailures 1\ncomplete 2"
    assert results(rows, log) == {"a": 0, "b": 3}
    for bad in (log[:-1], log.replace("case 2", "case 1"), log + "\ncase 1"):
        with pytest.raises(ValueError):
            results(rows, bad)
    vs = "uniform vec4 c[128];\nuniform vec2 u_depth;"
    assert budget(vs, "")["vs_uniform"] == (129, 128)
    for source in ("before", "after"):
        (tmp_path / "same.vert").write_text(source)
        (tmp_path / "same.frag").write_text("fragment")
        digest = next(collect([tmp_path]))[0]["sha256"]
        if source == "before":
            known = {digest: 0}
        else:
            assert digest not in known


def test_indexed_warning():
    from shader_preflight import indexed_warning

    assert indexed_warning(12) is None
    assert indexed_warning(15) is None
    for count in (16, 17, 18, 24, 48):
        assert "CUSTOM-8" in indexed_warning(count)
