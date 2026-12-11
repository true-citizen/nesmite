#!/usr/bin/env python3
"""Makes assets/nes20.db, the NES 2.0 headers that replace those of the ROM files it lists, from the
NES 2.0 XML database (nes20db.xml), see docs/llm/compatibility.md.

A ROM is listed by the CRC-32 of the file after its header, whose top BUCKET_BITS bits pick its
bucket. Its header, bytes 4 to 15 of an NES 2.0 header, is held in three tables of distinct parts, as
the sizes, the board and the rest repeat far more than their combinations do. The file is a header
(magic, check, format, then the counts of records, headers, boards, sizes and extras: eight
little-endian u32), then:
- a record per ROM ordered by CRC (u32): the CRC's other bits above the number of its header,
- the distinct headers (u32): the numbers of its board, sizes and extras, from the top bit down,
- where each bucket starts in the records, then the record count (u16 each),
- the boards (bytes 6 to 8 each), sizes (4, 5 and 9 to 11) and extras (12 to 15).
The check is the CRC-32 of what follows it.

Test ROMs (the DB's Homebrew\\Tests) are left out: their own headers are what their authors chose for
emulators, which gives them the PRG RAM where they report their results.
"""

import argparse
import itertools
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

from lib.nes20_db import BOARD_BITS, BUCKET_BITS, EXTRAS_BITS, FORMAT, MAGIC, SIZES_BITS


def rom_size_fields(size, unit):
    """A ROM size as its header's LSB byte and MSB nibble: in units, or else as 2^E * (MM * 2 + 1)."""
    if size % unit == 0 and size // unit < 0xF00:
        return size // unit & 0xFF, size // unit >> 8
    for exponent in range(64):
        if size >> exponent << exponent == size and (size >> exponent) in (1, 3, 5, 7):
            return exponent << 2 | (size >> exponent) // 2, 0xF
    raise ValueError(f"ROM size {size} has no NES 2.0 encoding")


def ram_shift(size):
    """A RAM size as its header's shift count: 64 << count bytes, 0 for none."""
    if size == 0:
        return 0
    shift = (size // 64).bit_length() - 1
    if not 1 <= shift <= 15 or 64 << shift != size:
        raise ValueError(f"RAM size {size} has no NES 2.0 encoding")
    return shift


def mirroring_bits(mirroring, mapper):
    """Byte 6's bits 0 and 3, which mappers 30 and 218 use in their own ways."""
    table = {30: {"H": 0, "V": 1, "1": 8, "4": 9}, 218: {"H": 0, "V": 1, "0": 8, "1": 9}}
    return table.get(mapper, {"H": 0, "V": 1, "4": 8})[mirroring]


def console_fields(game, number):
    """Console type in byte 7, and byte 13: the Vs. System PPU and hardware, or an extended type."""
    console = number("console", "type")
    if console == 1:
        return 1, number("vs", "ppu") | number("vs", "hardware") << 4
    return (console, 0) if console < 3 else (3, console)


def record(game):
    def element(tag):
        found = game.findall(tag)
        if len(found) > 1:
            raise ValueError(f"several <{tag}>")
        return found[0] if found else None

    def number(tag, attribute, default=None):
        e = element(tag)
        if e is None:
            if default is None:
                raise ValueError(f"no <{tag}>")
            return default
        return int(e.get(attribute), 16 if attribute == "crc32" else 10)

    mapper = number("pcb", "mapper")
    submapper = number("pcb", "submapper")
    prg_lsb, prg_msb = rom_size_fields(number("prgrom", "size"), 16 * 1024)
    chr_lsb, chr_msb = rom_size_fields(number("chrrom", "size", 0), 8 * 1024)
    if mapper > 0xFFF or submapper > 0xF:
        raise ValueError("mapper or submapper out of range")
    flags6 = (mirroring_bits(element("pcb").get("mirroring"), mapper) | number("pcb", "battery") << 1
              | (element("trainer") is not None) << 2 | (mapper & 0x0F) << 4)
    console_type, console_byte = console_fields(game, number)
    flags7 = 0x08 | (mapper & 0xF0) | console_type
    header = bytes([
        prg_lsb,
        chr_lsb,
        flags6,
        flags7,
        mapper >> 8 | submapper << 4,
        prg_msb | chr_msb << 4,
        ram_shift(number("prgram", "size", 0)) | ram_shift(number("prgnvram", "size", 0)) << 4,
        ram_shift(number("chrram", "size", 0)) | ram_shift(number("chrnvram", "size", 0)) << 4,
        number("console", "region"),
        console_byte,
        number("miscrom", "number", 0),
        number("expansion", "type"),
    ])
    return number("rom", "crc32"), header


def split_header(header):
    """A header's board, sizes and extras."""
    return header[2:5], header[:2] + header[5:8], header[8:]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("xml", help="nes20db.xml")
    parser.add_argument("db", help="the DB to write, e.g. assets/nes20.db")
    args = parser.parse_args()
    records = {}
    tree = ET.parse(args.xml, ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)))
    for game in tree.getroot().iter("game"):
        # the files listed, as "<category>\\<file>; ..."
        files = next((c.text.strip().split("; ") for c in game if c.tag is ET.Comment), [])
        if any(f.startswith("Homebrew\\Tests\\") for f in files):
            continue
        try:
            crc, header = record(game)
        except (ValueError, TypeError, KeyError) as e:
            sys.exit(f"Error: {e} in {ET.tostring(game, encoding='unicode')[:300]}")
        if records.get(crc, header) != header:
            sys.exit(f"Error: ROM {crc:08X} listed with different headers")
        records[crc] = header
    headers = sorted(set(records.values()))
    numbers = {header: i for i, header in enumerate(headers)}
    boards, sizes, extras = (sorted(set(parts)) for parts in zip(*map(split_header, headers)))
    board_numbers, sizes_numbers, extras_numbers = ({part: i for i, part in enumerate(table)} for table in (boards, sizes, extras))
    bucket_sizes = [0] * (1 << BUCKET_BITS)
    for crc in records:
        bucket_sizes[crc >> (32 - BUCKET_BITS)] += 1
    if (len(headers) > 1 << BUCKET_BITS or len(records) > 0xFFFF or len(boards) > 1 << BOARD_BITS
            or len(sizes) > 1 << SIZES_BITS or len(extras) > 1 << EXTRAS_BITS):
        sys.exit("Error: too many ROMs or headers for the format")

    def header_numbers(header):
        board, size, extra = split_header(header)
        return board_numbers[board] << (SIZES_BITS + EXTRAS_BITS) | sizes_numbers[size] << EXTRAS_BITS | extras_numbers[extra]

    starts = [0, *itertools.accumulate(bucket_sizes)]
    data = (struct.pack("<6I", FORMAT, len(records), len(headers), len(boards), len(sizes), len(extras))
            + b"".join(struct.pack("<I", (crc << BUCKET_BITS | numbers[records[crc]]) & 0xFFFFFFFF) for crc in sorted(records))
            + b"".join(struct.pack("<I", header_numbers(header)) for header in headers)
            + struct.pack(f"<{len(starts)}H", *starts)
            + b"".join(boards) + b"".join(sizes) + b"".join(extras))
    with open(args.db, "wb") as f:
        f.write(struct.pack("<2I", MAGIC, zlib.crc32(data)) + data)
    print(f"{len(records)} ROMs, {len(headers)} headers ({len(boards)} boards, {len(sizes)} sizes, {len(extras)} extras), "
          f"{8 + len(data)} bytes")


if __name__ == "__main__":
    main()
