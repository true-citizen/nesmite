#!/usr/bin/env python3
"""Makes mite.uf2 in a firmware build folder: what `device.py install` writes to flash, the firmware and
the DB, for a board started with BOOTSEL held, which shows up as a USB drive to copy the file to. Or, for
a build for pico-bootLoader (MITE_PICO_BOOTLOADER), for that program to install from the SD card.
"""

import argparse
import os
import struct

from lib.common import fail, write_file
from lib.flash_image import (COLD_TEXT_BASE, FLASH_BASE, IMAGE_BASE, NES20_DB_BASE, PAGE, SECTOR, Elf, installed_firmware,
                             nes20_db_image, sectors_of)

# UF2 (github.com/microsoft/uf2): 512-byte blocks, each with a page of flash, its address and the
# chip's family
UF2_BLOCK = struct.Struct(f"<8I{PAGE}s{476 - PAGE}sI")  # magic magic flags addr size number count family data extensions magic
UF2_MAGIC_START = 0x0A324655, 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
UF2_FLAG_FAMILY = 0x2000
UF2_FLAG_EXTENSIONS = 0x8000
UF2_FAMILIES = {"rp2040": 0xE48BFF56, "rp2350-arm": 0xE48BFF59, "rp2350-riscv": 0xE48BFF5A}
# What picotool adds first for the RP2350 (erratum RP2350-E10): a block of the absolute family, which
# the bootrom ignores (its extension says so), at the flash's end
UF2_FAMILY_ABSOLUTE = 0xE48BFF57
UF2_IGNORE_BLOCK = struct.pack("<I", 0x9957E304)
E10_BLOCK_ADDR = 0x10FFFF00


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", metavar="BUILD_DIR")
    build = parser.parse_args().build
    elf = Elf(os.path.join(build, "mite_pico.elf"))
    loader_elf = Elf(os.path.join(build, "mite_loader.elf"))
    if loader_elf.cpu != elf.cpu:
        fail(f"{loader_elf.path} is for {loader_elf.cpu}, but {elf.path} for {elf.cpu}")
    offset, loader, cold_text, header, data = installed_firmware(elf, loader_elf)
    parts = [(FLASH_BASE + offset, loader), (COLD_TEXT_BASE + offset, cold_text), (IMAGE_BASE + offset, header + data),
             (NES20_DB_BASE + offset, nes20_db_image())]
    if wireless := elf.wireless_firmware():
        addr, header, firmware = wireless
        parts.append((addr, header + firmware))
    # In whole sectors: the RP2040's bootrom erases a sector at each 16th block of the file, the one that
    # block goes to, so each sector's pages must be 16 blocks of their own.
    parts = [(addr, part.ljust(sectors_of(len(part)) * SECTOR, b"\xff")) for addr, part in parts]
    if offset:  # pico-bootLoader checks the file's pages against all the flash they span: no gaps
        parts = [(parts[0][0], b"".join(part.ljust(next_addr - addr, b"\xff")
                                        for (addr, part), (next_addr, _) in zip(parts, parts[1:])) + parts[-1][1])]
    pages = [(addr + at, part[at : at + PAGE]) for addr, part in parts for at in range(0, len(part), PAGE)]
    block = lambda flags, addr, page, number, count, family, extensions=b"": UF2_BLOCK.pack(
        *UF2_MAGIC_START, flags, addr, PAGE, number, count, family, page, extensions, UF2_MAGIC_END)
    uf2 = b""
    if elf.chip == "rp2350" and not offset:  # for the bootrom alone
        uf2 += block(UF2_FLAG_FAMILY | UF2_FLAG_EXTENSIONS, E10_BLOCK_ADDR, b"\xef" * PAGE, 0, 2, UF2_FAMILY_ABSOLUTE,
                     UF2_IGNORE_BLOCK)
    uf2 += b"".join(block(UF2_FLAG_FAMILY, addr, page, number, len(pages), UF2_FAMILIES[elf.cpu])
                    for number, (addr, page) in enumerate(pages))
    write_file(os.path.join(build, "mite.uf2"), uf2, "the UF2")


if __name__ == "__main__":
    main()
