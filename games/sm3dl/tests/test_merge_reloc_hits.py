from merge_reloc_hits import parse

LOG = """\
E mmu [Memory]: MISSED_RELOC guest_pc=0x70401004 orig_pc=0x00101004 lr=0x70400120 addr=0x00100004 is_write=0
E mmu [Memory]: MISSED_RELOC guest_pc=0x70401004 orig_pc=0x00101004 lr=0x70400120 addr=0x00100008 is_write=1
E mmu [Memory]: MISSED_RELOC guest_pc=0x00123450 orig_pc=0xFFFFFFFF lr=0x70402000 addr=0x00123450 is_write=2
E mmu [Memory]: MISSED_TLS guest_pc=0x70401008 orig_pc=0x00101008 lr=0x70400120
"""


def test_parse_groups_by_original_pc():
    hits = parse(LOG)
    assert hits[0x00101004] == {(0x00100004, 0), (0x00100008, 1)}
    assert hits[0xFFFFFFFF] == {(0x00123450, 2)}
    assert len(hits) == 2
