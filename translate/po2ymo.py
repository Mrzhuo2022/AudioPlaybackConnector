#!/usr/bin/env python
import argparse
import struct
from pathlib import Path

import polib


def fnv1a_32(data):
    value = 0x811c9dc5
    for byte in data:
        value = ((value ^ byte) * 0x01000193) & 0xffffffff
    return value


def po2ymo(infile, outfile):
    units = {}
    catalog = polib.pofile(str(infile), encoding="utf-8")
    for entry in catalog.translated_entries():
        if entry.msgid_plural:
            raise ValueError("YMO does not support plural translations")
        source = entry.msgid
        if entry.msgctxt:
            source = f"{entry.msgctxt}\x04{source}"
        key = fnv1a_32(source.encode("utf-16le"))
        if key in units:
            raise ValueError(f"Duplicate translation hash for {source!r}")
        units[key] = entry.msgstr.encode("utf-16le") + b"\x00\x00"

    offset = 2 + 6 * len(units)
    if offset + sum(map(len, units.values())) > 0xffff:
        raise ValueError("Catalog exceeds the YMO size limit")

    table = bytearray(struct.pack("<H", len(units)))
    for key, data in units.items():
        table.extend(struct.pack("<IH", key, offset))
        offset += len(data)
    outfile.write_bytes(table + b"".join(units.values()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Compile a PO catalog into a YMO resource")
    parser.add_argument("infile", type=Path)
    parser.add_argument("outfile", type=Path)
    args = parser.parse_args()
    po2ymo(args.infile, args.outfile)
