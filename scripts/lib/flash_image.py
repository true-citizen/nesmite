"""What a board's flash holds when NESmite is installed, read from a firmware build, for
scripts/device.py, which writes it over SWD, and scripts/make_uf2.py, which makes a UF2 of it."""

import os
import struct
import zlib
from collections import namedtuple

from . import nes20_db
from .common import fail, read_file

chip_of = lambda cpu: "rp2040" if cpu == "rp2040" else "rp2350"

# SRAM, with the RP2040's unstriped alias, below the peripherals
SRAM_BASE = 0x20000000
SRAM_WINDOW = 0x2000000
FLASH_BASE = 0x10000000
# pico-bootLoader keeps the flash's first 512 KiB: a build for it (MITE_PICO_BOOTLOADER) lays out the same
# after them
PICO_BOOTLOADER_SIZE = 0x80000

# Mirrors src/platform/pico/storage/image.hpp: the loader, the cold code (mite_cold_text.incl), the
# installed firmware, the ROM header DB, the FDS BIOS, then the ROM cache (rom_cache.hpp) up to the
# end of flash
LOADER_SIZE = 8 * 1024
COLD_TEXT_BASE = 0x10002000
COLD_TEXT_SIZE = 248 * 1024
COLD_TEXT_MAGIC = 0x54434D4E  # "NMCT"
IMAGE_BASE = 0x10040000
IMAGE_SIZE = 192 * 1024
IMAGE_MAGIC = 0x49464D4E  # "NMFI"
IMAGE_SEGMENT_CAPACITY = 28
IMAGE_HEADER = struct.Struct(f"<8I{2 * IMAGE_SEGMENT_CAPACITY}I")  # magic check data_size entry ram_image_size cold_text_size cold_text_crc segment_count segments
NES20_DB_BASE = IMAGE_BASE + IMAGE_SIZE
NES20_DB_SIZE = 128 * 1024
FDS_BIOS_BASE = NES20_DB_BASE + NES20_DB_SIZE
FDS_BIOS_SIZE = 8192
SECTOR = 4096
PAGE = 256
ROM_CACHE_BASE = FDS_BIOS_BASE + FDS_BIOS_SIZE
# Bluetooth builds: the wireless chip firmware, linked into its flash area after a header page with its CRC
WIRELESS_FIRMWARE_MAGIC = 0x46574D4E  # "NMWF"
WIRELESS_FIRMWARE_HEADER = struct.Struct("<3I")  # magic size crc
sectors_of = lambda size: (size + SECTOR - 1) // SECTOR  # flash sectors spanned


def arm_cpu_arch(data, offset, size):
    """Tag_CPU_arch from an .ARM.attributes section, or None."""
    def uleb(pos):
        value = shift = 0
        while True:
            b = data[pos]
            value |= (b & 0x7F) << shift
            pos, shift = pos + 1, shift + 7
            if b < 0x80:
                return value, pos

    pos, end = offset + 1, offset + size  # after the format version
    while pos < end:
        length, = struct.unpack_from("<I", data, pos)
        vendor_end = data.index(b"\0", pos + 4)
        if data[pos + 4 : vendor_end] == b"aeabi" and data[vendor_end + 1] == 1:  # Tag_File
            tag_pos = vendor_end + 6
            while tag_pos < pos + length:
                tag, tag_pos = uleb(tag_pos)
                if tag in (4, 5, 67) or (tag > 32 and tag % 2):  # strings
                    tag_pos = data.index(b"\0", tag_pos) + 1
                    continue
                value, tag_pos = uleb(tag_pos)
                if tag == 6:
                    return value
        pos += length
    return None


class Elf:
    """The bits of an ELF32 needed to boot it: its CPU, entry point, symbols and what it loads."""

    def __init__(self, path):
        data = read_file(path, "firmware")
        if data[:4] != b"\x7fELF" or data[4] != 1:
            fail(f"{path} isn't an ELF32 file")
        self.path = path
        machine, = struct.unpack_from("<H", data, 18)
        self.entry, = struct.unpack_from("<I", data, 24)
        shoff, = struct.unpack_from("<I", data, 32)
        shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 46)
        sections = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize) for i in range(shnum)]
        names = sections[shstrndx][4]
        section_name = lambda sh: data[names + sh[0] : data.index(b"\0", names + sh[0])]
        if machine == 243:
            self.cpu = "rp2350-riscv"
        elif machine == 40:
            attributes = next((sh for sh in sections if section_name(sh) == b".ARM.attributes"), None)
            cpu_arch = attributes and arm_cpu_arch(data, attributes[4], attributes[5])
            self.cpu = "rp2040" if cpu_arch == 12 else "rp2350-arm"  # v6S-M: Cortex-M0+
        else:
            fail(f"{path} isn't an RP2040 or RP2350 firmware")
        self.chip = chip_of(self.cpu)
        phoff, = struct.unpack_from("<I", data, 28)
        phentsize, phnum = struct.unpack_from("<HH", data, 42)
        # what's loaded into SRAM and flash, by address
        self.segments, self.flash_segments = [], []
        for i in range(phnum):
            kind, offset, _, paddr, filesz = struct.unpack_from("<IIIII", data, phoff + i * phentsize)
            if kind == 1 and filesz:  # PT_LOAD
                in_sram = SRAM_BASE <= paddr < SRAM_BASE + SRAM_WINDOW
                (self.segments if in_sram else self.flash_segments).append((paddr, data[offset : offset + filesz]))
        self.symbols = {}
        for sh in sections:
            if sh[1] != 2:  # SHT_SYMTAB
                continue
            strtab = sections[sh[6]]
            for off in range(sh[4], sh[4] + sh[5], 16):
                name, value, size = struct.unpack_from("<III", data, off)
                end = data.index(b"\0", strtab[4] + name)
                self.symbols[data[strtab[4] + name : end].decode()] = (value, size)

    def read(self, addr, size):
        """What the program loads at addr"""
        for start, segment in self.segments + self.flash_segments:
            if start <= addr and addr + size <= start + len(segment):
                return segment[addr - start : addr + size - start]
        fail(f"{addr:#x} isn't loaded by {self.path}")

    def symbol(self, name):
        if name not in self.symbols:
            fail(f"Symbol {name} not found in {self.path}")
        return self.symbols[name]

    def wireless_firmware(self):
        """(area address, header page, firmware) of the wireless chip firmware, None without Bluetooth"""
        start, end = (self.symbols.get(f"__wireless_firmware_{s}", (0, 0))[0] for s in ("start", "end"))
        if start == end:
            return None
        firmware = self.read(start, end - start)
        header = WIRELESS_FIRMWARE_HEADER.pack(WIRELESS_FIRMWARE_MAGIC, len(firmware), zlib.crc32(firmware))
        return start - PAGE, header.ljust(PAGE, b"\xff"), firmware

    def cold_text(self, base):
        """The firmware's flash area at base: cold code, then the mappers' code (copied to SRAM by the firmware)"""
        cold_text = bytearray()
        wireless = self.wireless_firmware()
        for paddr, segment in self.flash_segments:
            if wireless and paddr == wireless[0] + PAGE:
                continue
            start = paddr - base
            if not 0 <= start <= start + len(segment) <= IMAGE_BASE - COLD_TEXT_BASE:
                fail(f"Unexpected segment at {paddr:#x} in {self.path}")
            cold_text.extend(b"\xff" * (start + len(segment) - len(cold_text)))
            cold_text[start : start + len(segment)] = segment
        return bytes(cold_text)

    def ram_image_size(self):
        """The RP2350's RAM image for the bootrom, up to the heap"""
        return sectors_of(self.symbol("__end__")[0] - SRAM_BASE) * SECTOR


def nes20_db_image():
    """The DB as its flash area holds it, or fails if it doesn't fit."""
    db = nes20_db.read()
    if len(db) > NES20_DB_SIZE:
        fail(f"The DB takes {len(db)} bytes, more than the {NES20_DB_SIZE} its flash area holds")
    return db


# The firmware as installed: the loader at the flash's start (plus offset, after pico-bootLoader), the cold
# code, then the image that the loader copies to SRAM and starts (src/platform/pico/storage/image.hpp), its
# header page and the rest
Firmware = namedtuple("Firmware", "offset loader cold_text header data")


def installed_firmware(elf, loader_elf):
    """The firmware's parts in flash, or fails if one doesn't fit."""
    loader = read_file(os.path.splitext(loader_elf.path)[0] + ".bin", "loader")
    if len(loader) > LOADER_SIZE:
        fail(f"The loader takes {len(loader)} bytes, more than the {LOADER_SIZE} its flash area holds")
    offset = min(addr for addr, _ in loader_elf.flash_segments) - FLASH_BASE
    if offset not in (0, PICO_BOOTLOADER_SIZE):
        fail(f"{loader_elf.path} starts at {FLASH_BASE + offset:#x}, neither at the flash's start nor after pico-bootLoader")
    cold_text = elf.cold_text(COLD_TEXT_BASE + offset)
    if len(cold_text) > COLD_TEXT_SIZE:
        fail(f"The cold code takes {len(cold_text)} bytes, more than the {COLD_TEXT_SIZE} its flash area holds")
    stack = loader_elf.symbol("__StackBottom")[0], loader_elf.symbol("__StackTop")[0]
    if any(addr < stack[1] and stack[0] < addr + len(data) for addr, data in elf.segments):
        fail(f"The firmware overlaps the loader's stack at {stack[0]:#x}")
    if len(elf.segments) > IMAGE_SEGMENT_CAPACITY:
        fail(f"{elf.path} has more than {IMAGE_SEGMENT_CAPACITY} segments")
    data = b"".join(segment + bytes(-len(segment) % 4) for _, segment in elf.segments)
    if PAGE + len(data) > IMAGE_SIZE:
        fail(f"The firmware takes {len(data)} bytes, more than the {IMAGE_SIZE - PAGE} its flash area holds")
    segments = [value for addr, segment in elf.segments for value in (addr, len(segment))]
    segments += [0] * (2 * IMAGE_SEGMENT_CAPACITY - len(segments))
    fields = [len(data), elf.entry, elf.ram_image_size() if elf.chip == "rp2350" else 0, len(cold_text),
              zlib.crc32(cold_text), len(elf.segments), *segments]
    check = zlib.crc32(IMAGE_HEADER.pack(0, 0, *fields)[8:] + data)
    return Firmware(offset, loader, cold_text, IMAGE_HEADER.pack(IMAGE_MAGIC, check, *fields), data)
