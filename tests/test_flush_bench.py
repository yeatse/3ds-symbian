import csv

import pytest

from flush_bench import GROUP_REQUIRED, REQUIRED, matched, read, report


def sample(i):
    on = int(i % 4 in (1, 2))
    frames = 20 if not on else 30
    return dict(
        dict.fromkeys(REQUIRED, 0),
        frames=frames,
        draws=95 * frames,
        verts=31752 * frames,
        sec_ms=1000,
        vb_gap2=frames if on else 0,
        vb_gap3=0 if on else frames - (i == 0),
        draw_timing=1,
        early_flush=on,
        flush_eligible=frames,
        flush_calls=frames * on,
        lead_n=frames,
        other_first_n=frames,
        list5_samples=frames,
        list5_elapsed_us=frames * (40000 - 10000 * on),
    )


def write(tmp_path, rows, fields=REQUIRED):
    path = tmp_path / "perf.csv"
    with path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)
    return path


def test_abba(tmp_path, capsys):
    rows = [sample(i) for i in range(12)]
    rows[4]["compiles"] = 1
    data = read(write(tmp_path, rows))
    report(data, 2, 12)
    output = capsys.readouterr().out
    assert "9-12 draws" in output and "1 matched" in output
    assert "fps +10.000" in output and "list5_ms -10.000" in output
    report(data, 2, 11)
    assert "No comparable" in capsys.readouterr().out


@pytest.mark.parametrize(
    "key", ["early_flush", "flush_calls", "lead_n", "vb_gap3", "long_recheck"]
)
def test_bad_schedule(tmp_path, key):
    rows = [sample(i) for i in range(4)]
    rows[1][key] += 1
    with pytest.raises(ValueError, match="window 2"):
        read(write(tmp_path, rows))


@pytest.mark.parametrize(
    "key", ["tex_uploads", "focus_lost_n", "draws", "verts", "merged_presents"]
)
def test_unmatched(key):
    rows = [sample(i) for i in range(4)]
    rows[2][key] += 5000
    assert not matched(rows)


def group_sample(i):
    base = sample(i)
    row = {k: base.get(k, 0) for k in GROUP_REQUIRED}
    if base["early_flush"]:
        row.update(
            group_streams=1, group_draws=30, group_indices=6000,
            group_bytes=90000, vbo_upload_bytes=2048, ebo_reuse_bytes=12000,
        )
    return row


def test_group_windows(tmp_path, capsys):
    rows = [group_sample(i) for i in range(8)]
    rows[1]["draws"] += 110
    rows[3]["verts"] += 5000
    rows[4].update(
        draw_peak_stage=2, draw_peak_us=60000, draw_peak_at=2,
        long_l2_n=1, long_l2_wall_us=70000, long_l2_cpu_us=15000,
        long_l2_mixes=3, tex_uploads=1,
    )
    data = read(write(tmp_path, rows, GROUP_REQUIRED))
    report(data)
    out = capsys.readouterr().out
    assert "1 matched" in out and "ebo_reuse_bytes +400.000" in out
    assert "5 uniforms 60000" in out and "mixes 3" in out
    rows[1]["draws"] += 11
    assert not matched(rows[:4])
    rows[1] = group_sample(1)
    rows[1].update(group_draws=0, group_indices=0, group_bytes=0)
    assert not matched(rows[:4])


@pytest.mark.parametrize(
    "key", ["group_streams", "group_bytes", "draw_peak_stage", "long_l2_svcs"]
)
def test_group_schedule(tmp_path, key):
    rows = [group_sample(i) for i in range(4)]
    rows[0][key] += 1
    with pytest.raises(ValueError, match="window 1"):
        read(write(tmp_path, rows, GROUP_REQUIRED))
