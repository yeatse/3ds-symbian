"""Synthetic timer, HLE lock and driver traces, independent of the device."""

import pytest

from stall_trace import Event, MASK, RECORD, SYNC, Witnesses, decode, main


def record(kind, a=0, b=0, aux=MASK, detail=0):
    return RECORD.pack(kind, detail, a & MASK, b & MASK, aux & MASK)


def block(*events, anchor=50000, ms=50, dropped=0, flags=3):
    return b"".join([
        record(1, aux=4000, detail=flags), *events, record(2),
        record(SYNC, anchor, ms, 1000000, dropped),
    ])


def test_timer_and_guest_wrap():
    events, warnings = decode(block(
        record(7, -12000, 2000, -3000, 0x705),
        record(5, -5000, 4000, 4000),
        record(22, -5000, 1000, 122, 36),
        anchor=5000,
    ))
    assert not warnings
    found = {e.name: e for e in events}
    assert found["guest.wake"] == Event("guest.wake", 33, 42, 0x705, None, 1)
    assert found["guest.relock"].ms == 5
    assert found["vblank"].ms == 5
    assert found["gl.normals"] == Event("gl.normals", 40, 46, 36, 0.122, 1)


def test_program_and_palette_events():
    events, warnings = decode(block(
        *(record(kind, 11000, 14000, 57, 12) for kind in range(28, 32)),
        record(32, 23000, 33000, 78, (42 << 7) | 45),
        record(33, 33000, 43000, 91, (511 << 7) | 93),
    ))
    assert not warnings
    assert {e.name: e.detail for e in events} == {
        "gl.link": 12, "gl.link_status": 12, "gl.reflect": 12,
        "gl.first_check": 12, "gl.palette": 720,
        "gl.constants": 1488,
    }
    assert events[-2].program == 42
    assert events[-1].program is None


def test_correlation_is_local_and_reports_mixed_evidence():
    gl = Event("gl.constants", 10, 30, session=1)
    normal = Event("normal", 8, 29, session=1)
    lower = Event("lower", 17, 17.1, session=1)
    other = Event("lower", 16, 16, session=2)
    edge = Event("lower", 29, 29.5, session=1)
    assert Witnesses([other, edge]).evidence(gl)[0] == "unclear"
    assert Witnesses([lower]).evidence(gl)[0] == "lower-ran"
    assert Witnesses([normal, other]).evidence(gl)[0] == "normal-late"
    label, same, low, _ = Witnesses([normal, lower]).evidence(gl)
    assert label == "mixed" and same[1] == 19 and low[0] == 1


def test_partial_and_missing_records():
    raw = block(record(10, 1000, 15000), flags=1, dropped=8)
    events, warnings = decode(raw + block(record(13, 25000, 39000)) + b"ab")
    assert [e.session for e in events] == [1, 2]
    assert events[0].cpu_max is None
    assert len(warnings) == 3
    with pytest.raises(ValueError, match="unknown"):
        decode(record(99))
    with pytest.raises(ValueError, match="outside"):
        decode(block(record(7, 1000, 5000, 7000)))
    with pytest.raises(ValueError, match="frequency"):
        decode(record(SYNC, aux=0))
    with pytest.raises(ValueError, match="no complete"):
        decode(b"")


@pytest.mark.parametrize(("csv_text", "fps"), [
    ("uptime_ms,sec_ms,frames\n1000,1000,10\n", "10.0"),
    ("uptime_ms,sec_ms,frames,skipped_frames\n1000,1000,10,5\n", "5.0"),
])
def test_cli_aligns_with_csv(tmp_path, capsys, csv_text, fps):
    trace = tmp_path / "stalls.bin"
    trace.write_bytes(block(
        record(24, 8000, 30000, 300, 36), record(4, 12000, 16100, 4000),
        record(11, 40000, 49000), ms=1000,
    ))
    (tmp_path / "perf.csv").write_text(csv_text)
    assert main([str(trace), "--from", "0.9", "--to", "0.99"]) == 0
    out = capsys.readouterr().out
    assert "gl.composed_normals" in out and f" {fps} lower-ran" in out
    assert "gsp.lock" not in out


def test_renderer_only_sessions(tmp_path, capsys):
    trace = tmp_path / "stalls.bin"
    frame = b"".join([
        record(1, aux=0), record(31, 1000, 23000, 160, 42),
        record(SYNC, 25000, 25, 1000000), record(2),
        record(SYNC, 26000, 26, 1000000),
    ])
    trace.write_bytes(frame * 2)
    events, warnings = decode(trace.read_bytes())
    assert not warnings and [e.session for e in events] == [1, 2]
    assert events[0] == Event("gl.first_check", 1, 23, 42, 0.16, 1)
    assert main([str(trace)]) == 0
    out, err = capsys.readouterr()
    assert not err and "gl.first_check" in out
    assert "lower-ran" not in out and "unclear" not in out
    assert "incomplete probes" in decode(block(flags=0))[1][0]
