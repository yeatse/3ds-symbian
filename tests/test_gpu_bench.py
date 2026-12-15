import csv

import pytest

from gpu_bench import (
    BLEND_FIELDS,
    FIELDS,
    GROUP_FIELDS,
    STREAM_FIELDS,
    VARIANTS,
    incremental,
    paired,
    read,
    report,
    validate,
)


def fixture():
    base = dict.fromkeys(FIELDS, 0)
    base.update(
        mode="capture",
        draws=5,
        candidates=5,
        vertices=50,
        draw_us=-1,
        draw_cpu_us=-1,
    )
    yield base
    for rnd in range(12):
        phase = rnd % 4
        order = list(VARIANTS)
        if rnd >= 6:
            order.reverse()
        order = order[rnd % 6 :] + order[: rnd % 6]
        for slot in range(13):
            mode = order[slot // 2] if slot % 2 else "full"
            lanes = {
                "draw75": [0, 1, 2],
                "draw50": [0, 2],
                "draw25": [0],
                "no_draw": [],
            }.get(mode, range(4))
            n = sum((i + phase) % 4 in lanes for i in range(5))
            profile = mode == "profile"
            yield dict(
                base,
                mode=mode,
                slot=slot,
                iteration=rnd,
                phase=phase,
                draws=n,
                vertices=n * (3 if mode == "tiny" else 10),
                peak_stage=3 if profile else 4,
                peak_at=5,
                draw_us=100 if profile else -1,
                submit_us=1000 + 100 * n + slot,
                submit_cpu_us=800,
                cpu_us=800,
            )


def test_neighbor_controls(tmp_path, capsys):
    path = tmp_path / "bench.csv"
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS)
        writer.writeheader()
        writer.writerows(fixture())
    rows = read(path)
    assert paired(rows, "no_draw", "wall_us") == [500] * 12
    assert paired(rows, "tiny", "wall_us") == [0] * 12
    rows[0]["cpu_us"] = -1
    assert len(paired(rows, "draw75", "cpu_us")) == 11
    report(rows)
    assert "156 timed replays" in capsys.readouterr().out


@pytest.mark.parametrize(
    "key", ["draws", "slot", "texture", "candidates", "cpu_us", "vertices"]
)
def test_bad_comparison(key):
    rows = list(fixture())
    rows[2][key] += 1
    with pytest.raises(ValueError):
        validate(rows)


def test_truncated():
    with pytest.raises(ValueError, match="incomplete"):
        validate(list(fixture())[:-1])


def stream_fixture():
    cap = next(fixture())
    cap.update(dict.fromkeys(STREAM_FIELDS, 0))
    cap.update(vertices=2000)
    yield cap
    for rnd in range(8):
        pair = ["packed", "indexed"]
        if rnd % 2:
            pair.reverse()
        a, b = pair
        order = ["base"] + [a, "base", b, "base"] * 3
        for slot, mode in enumerate(order):
            n = 1536 if mode == "indexed" else 512
            yield dict(
                cap,
                mode=mode,
                iteration=rnd,
                phase=rnd % 4,
                slot=slot,
                buffer=n // 128,
                peak_stage=4,
                peak_at=5,
                submit_us=2000 - n,
                packed_bytes=3072 if mode != "base" else 0,
                ebo_draws=n // 512,
                ebo_indices=n,
                index_cmp_bytes=2 * n,
            )


def test_streams(tmp_path, capsys):
    path = tmp_path / "bench.csv"
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS + STREAM_FIELDS)
        writer.writeheader()
        writer.writerows(stream_fixture())
    rows = read(path)
    assert paired(rows, "packed", "wall_us") == [0] * 24
    assert paired(rows, "indexed", "wall_us") == [1024] * 24
    assert incremental(rows, "wall_us") == [1024] * 24
    rows[1]["cpu_us"] = -1
    assert len(incremental(rows, "cpu_us")) == 23
    report(rows)
    assert "1536 indices" in capsys.readouterr().out


@pytest.mark.parametrize(
    "i,key",
    [
        (1, "packed_bytes"),
        (2, "ebo_indices"),
        (3, "vertices"),
        (4, "index_cmp_bytes"),
        (5, "texture"),
        (6, "mode"),
    ],
)
def test_stream_contamination(i, key):
    rows = list(stream_fixture())
    if key == "mode":
        rows[i][key] = "indexed"
    else:
        rows[i][key] += 1
    with pytest.raises(ValueError):
        validate(rows)


def blend_fixture():
    for row in stream_fixture():
        direct = row["slot"] % 2
        if row["mode"] != "capture":
            row["mode"] = "direct" if direct else "blend"
        yield dict(
            row,
            copy_draws=4,
            bypass_draws=direct * 4,
            blend_calls=15 - direct * 6,
            toggle=4 + direct,
            buffer=10,
            ebo_indices=512,
            ebo_draws=1,
            packed_bytes=0,
            index_cmp_bytes=1024,
            submit_us=1500 - direct * 200,
        )


def test_blend(tmp_path, capsys):
    path = tmp_path / "bench.csv"
    with path.open("w", newline="") as stream:
        names = FIELDS + STREAM_FIELDS + BLEND_FIELDS
        writer = csv.DictWriter(stream, fieldnames=names)
        writer.writeheader()
        writer.writerows(blend_fixture())
    rows = read(path)
    assert paired(rows, "direct", "wall_us") == [200] * 48
    report(rows)
    assert "bypassed 4" in capsys.readouterr().out


@pytest.mark.parametrize(
    "key",
    BLEND_FIELDS + ["buffer", "attrib", "vertices", "ebo_indices", "toggle"],
)
def test_blend_contamination(key):
    rows = list(blend_fixture())
    rows[2][key] += 1
    with pytest.raises(ValueError):
        validate(rows)


def group_fixture():
    for row in stream_fixture():
        on = row["slot"] % 2
        if row["mode"] != "capture":
            row["mode"] = "grouped" if on else "separate"
        yield dict(
            row,
            group_draws=on * 2,
            group_indices=on * 512,
            group_bytes=on * 8192,
            buffer=11 + on * 3,
            ebo_indices=512 + on * 512,
            ebo_draws=1 + on * 2,
            packed_bytes=1024,
            index_cmp_bytes=1024 + on * 1024,
            submit_us=1500 - on * 100,
        )


def test_groups(tmp_path, capsys):
    path = tmp_path / "bench.csv"
    with path.open("w", newline="") as stream:
        names = FIELDS + STREAM_FIELDS + GROUP_FIELDS
        writer = csv.DictWriter(stream, fieldnames=names)
        writer.writeheader()
        writer.writerows(group_fixture())
    rows = read(path)
    assert paired(rows, "grouped", "wall_us") == [100] * 48
    report(rows)
    assert "Grouped 2/5 draws" in capsys.readouterr().out


@pytest.mark.parametrize(
    "key", GROUP_FIELDS + ["ebo_indices", "texture", "buffer", "vertices"]
)
def test_group_contamination(key):
    rows = list(group_fixture())
    rows[2][key] += 1
    with pytest.raises(ValueError):
        validate(rows)
