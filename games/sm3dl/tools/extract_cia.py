#!/usr/bin/env python3
"""Extracts exheader.bin, code.bin and romfs/ from a decrypted CIA or CCI.

Only NoCrypto NCCH content is accepted: this tool holds no console keys and
never decrypts. Output stays under the given directory, outside the repo.

Usage:
    extract_cia.py GAME.{cia,cci} OUTPUT_DIR
"""

import argparse
import hashlib
import json
import shutil
import struct
import sys
from pathlib import Path

MEDIA_UNIT = 0x200


def _align(value: int, alignment: int = 64) -> int:
    return (value + alignment - 1) // alignment * alignment


def content_offset(cia) -> int:
    """Returns the file offset of the CIA's content 0 or the CCI's partition 0."""
    header = cia.read(0x200)
    if header[0x100:0x104] == b"NCSD":
        return struct.unpack_from("<I", header, 0x120)[0] * MEDIA_UNIT
    size, _, _, cert, ticket, tmd, _, _ = struct.unpack_from("<IHHIIIIQ", header)
    return _align(size) + _align(cert) + _align(ticket) + _align(tmd)


def read_ncch(cia, base: int) -> dict:
    cia.seek(base)
    header = cia.read(0x200)
    if header[0x100:0x104] != b"NCCH":
        raise SystemExit("content 0 is not an NCCH partition")
    flags = header[0x188:0x190]
    if not flags[7] & 0x4:
        raise SystemExit("NCCH is encrypted; supply a decrypted image")

    def region(offset_field: int) -> tuple[int, int]:
        start, size = struct.unpack_from("<II", header, offset_field)
        return base + start * MEDIA_UNIT, size * MEDIA_UNIT

    return {
        "product_code": header[0x150:0x160].rstrip(b"\0").decode(),
        "program_id": f"{struct.unpack_from('<Q', header, 0x118)[0]:016X}",
        "version": struct.unpack_from("<H", header, 0x112)[0],
        "exheader_size": struct.unpack_from("<I", header, 0x180)[0],
        "exefs": region(0x1A0),
        "romfs": region(0x1B0),
        "base": base,
    }


def code_layout(exheader: bytes) -> dict:
    """Decodes the system control info code set from the exheader."""

    def segment(offset: int) -> dict:
        address, pages, size = struct.unpack_from("<III", exheader, offset)
        return {"address": address, "pages": pages, "size": size}

    text, rodata, data = segment(0x10), segment(0x20), segment(0x30)
    bss = struct.unpack_from("<I", exheader, 0x3C)[0]
    return {
        "title": exheader[0:8].rstrip(b"\0").decode(errors="replace"),
        "compressed": bool(exheader[0xD] & 1),
        "stack_size": struct.unpack_from("<I", exheader, 0x1C)[0],
        "text": text,
        "rodata": rodata,
        "data": data,
        "bss_size": bss,
        # .bss follows the .data bytes; the segment ends on a page boundary.
        "image_end": (data["address"] + data["size"] + bss + 0xFFF) & ~0xFFF,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("cia", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--no-romfs", action="store_true")
    args = parser.parse_args(argv)

    from pyctr.type.exefs import decompress_code
    from pyctr.type.romfs import RomFSReader

    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    with args.cia.open("rb") as cia:
        ncch = read_ncch(cia, content_offset(cia))
        cia.seek(ncch["base"] + 0x200)
        exheader = cia.read(0x800)
        layout = code_layout(exheader)
        (output / "exheader.bin").write_bytes(exheader)

        exefs_start, _ = ncch["exefs"]
        cia.seek(exefs_start)
        table = cia.read(0x200)
        code = None
        for index in range(10):
            name, offset, size = struct.unpack_from("<8sII", table, index * 16)
            name = name.rstrip(b"\0").decode("ascii")
            if not name:
                continue
            cia.seek(exefs_start + 0x200 + offset)
            section = cia.read(size)
            if name == ".code":
                code = section
            else:  # icon, banner, logo: the game may open them as files
                (output / f"exefs_{name}.bin").write_bytes(section)
        if code is None:
            raise SystemExit("ExeFS has no .code section")
        if layout["compressed"]:
            code = decompress_code(code)
        (output / "code.bin").write_bytes(code)

        if not args.no_romfs:
            romfs_start, romfs_size = ncch["romfs"]
            image = output / "romfs.ivfc"
            cia.seek(romfs_start)
            with image.open("wb") as stream:
                remaining = romfs_size
                while remaining:
                    chunk = cia.read(min(remaining, 1 << 20))
                    stream.write(chunk)
                    remaining -= len(chunk)
            target = output / "romfs"
            if target.exists():
                shutil.rmtree(target)
            with RomFSReader(image) as romfs:
                _extract_tree(romfs, "/", target)
                level3 = romfs.lv3_offset
            # fs:USER serves the SelfNCCH RomFS from level 3 on, as one file.
            with image.open("rb") as source, (output / "romfs.bin").open(
                "wb"
            ) as stream:
                source.seek(level3)
                shutil.copyfileobj(source, stream, 1 << 20)
            image.unlink()

    info = {
        **{k: v for k, v in ncch.items() if k not in ("exefs", "romfs")},
        "layout": layout,
        "code_size": len(code),
        "code_sha256": hashlib.sha256(code).hexdigest(),
        "exheader_sha256": hashlib.sha256(exheader).hexdigest(),
    }
    (output / "title.json").write_text(json.dumps(info, indent=2) + "\n")
    json.dump(info, sys.stdout, indent=2)
    print()
    return 0


def _extract_tree(romfs, path: str, target: Path) -> None:
    target.mkdir(parents=True, exist_ok=True)
    entry = romfs.get_info_from_path(path)
    for name in entry.contents:
        child = path.rstrip("/") + "/" + name
        info = romfs.get_info_from_path(child)
        if hasattr(info, "contents"):
            _extract_tree(romfs, child, target / name)
        else:
            with romfs.open(child) as source, (target / name).open("wb") as dst:
                shutil.copyfileobj(source, dst, 1 << 20)


if __name__ == "__main__":
    sys.exit(main())
