import struct

from extract_cia import code_layout


def test_code_layout_page_aligns_bss_after_data():
    exheader = bytearray(0x400)
    exheader[0:6] = b"CtrApp"
    exheader[0xD] = 1
    struct.pack_into("<III", exheader, 0x10, 0x100000, 976, 3994564)
    struct.pack_into("<I", exheader, 0x1C, 0x4000)
    struct.pack_into("<III", exheader, 0x20, 0x4D0000, 50, 203520)
    struct.pack_into("<III", exheader, 0x30, 0x502000, 103, 419992)
    struct.pack_into("<I", exheader, 0x3C, 414344)
    layout = code_layout(bytes(exheader))
    assert layout["compressed"]
    assert layout["rodata"]["address"] == 0x4D0000
    assert layout["image_end"] == 0x5CE000
