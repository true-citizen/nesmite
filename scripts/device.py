#!/usr/bin/env python3
"""Runs NESmite on an RP2040 or RP2350 board over SWD, see docs/llm/device.md. Each command's --help
gives its options.

  scripts/device.py COMMAND BUILD [ROM] [options]

BUILD is the firmware build: its name, e.g. pico2_riscv_hdmi for the Pico 2's RISC-V cores, built
in ../mite_build_<name> (see scripts/build.sh), or the path of any other build folder, such as one
configured by hand or a reference build. The folder's CMake cache tells the chip, the video output
and the board. With several probes attached, --probe or private/env/debug_probes.json picks the
board's (see docs/llm/device.md). Only one device.py can use a given probe at a time.

`run` resets the board, writes the firmware to flash where it changed, and starts it as at power-up
(the loader copies it to SRAM, and it then waits for the script). It runs the ROM for N frames,
playing the game's input in the test plan (as scripts/headless.py) unless --input is given,
prints the cycles per frame, and resets the board again (back to the default clock and voltage). If
the ROM isn't in the flash ROM cache yet, the firmware reserves space for it, and the script writes
it there and starts the firmware again. Flash is never written otherwise, but for assets/nes20.db
with --sd, whenever it changed, and the ROMs Home copies from the SD card.
A ROM that the DB lists is written as mite loads it, with the DB's header and without the bytes
appended to it, and an .fds file as the iNES image of its sides, with the best known FDS BIOS of its
folder written to flash too. --live shows the video and plays the audio on the build's output, at its pace. --verify also hashes
the video and audio output and compares them, and the final save state, with the headless runner
(with --live, the audio rate follows the output, so only the video).
--from-state starts from a save state, --to-state saves the final one (both streamed over SWD, as
the firmware doesn't keep whole states in RAM). Without a ROM, it runs Home (the screen listing the
SD card folders with --sd, else empty) instead, where A starts a game and Quit in the quick menu
returns (with a ROM, Quit ends the run). It leaves the SD card alone (default
settings, saving disabled) unless --sd.

`play` runs the ROM with the video output until Ctrl+C, controlled by the USB gamepad on the board's USB port
and the NES gamepads (see docs/llm/boards.md). It starts from the SD card's settings (or the defaults), with
the --overclock, --overclock-vblank, --no-sprite-limit, --scaling, --scanlines, --audio and --720p given over them
for the run, and writes them to the card when the quick menu closes with a setting changed (or
Home's Settings tab is left); save states go to the card too. Without a ROM, it starts in Home, and
Quit always returns there.
The first Ctrl+C stops the firmware, which lets go of the gamepad, a second one aborts.

`install` writes the firmware and the DB to flash, then starts the firmware as at power-up: in
Home with the video output and the gamepads, as `play` without a ROM does. As `run` and `play`
write their firmware the same way, the board starts the last one at power-up. They refuse to write
over flash that holds something else, such as a new board's demo: --overwrite does it anyway.

`light_gun_test` boots mite_light_gun_test, which flashes the LED in front of the light gun's lens
with pulses of growing length and prints what the gun's light sensor saw (only the Pico boards have
the LED: pico_composite).
"""

import argparse
import os
import re
import signal
import struct
import subprocess
import tempfile
import time
import zlib
from collections import Counter

from lib import nes20_db, paths, test_plan
from lib.common import fail, read_file, write_file
from lib.flash_image import (
    COLD_TEXT_BASE, COLD_TEXT_MAGIC, Elf, FDS_BIOS_BASE, FDS_BIOS_SIZE, FLASH_BASE, IMAGE_BASE, IMAGE_SIZE,
    NES20_DB_BASE, PAGE, ROM_CACHE_BASE, SECTOR, installed_firmware, nes20_db_image, sectors_of)
from lib.nes20_db import INES_HEADER_SIZE
from lib.probe import OpenOcd, add_build_options, enable_xip_reads, firmware_build, lock_probe, park, rescued

# OpenOCD's target by CPU
TARGETS = {"rp2040": "rp2040", "rp2350-arm": "rp2350", "rp2350-riscv": "rp2350-riscv"}
# Lines per frame of each build's video output
FRAME_LINES = {"hdmi": 525, "hdmi_720p": 750, "composite": 262, "lcd": 262}

ROM_CACHE_MAGIC = 0x43524D4E  # "NMRC"
# Mirror src/emu/cart.hpp and src/platform/common/storage/fds.cpp
FDS_MAPPER_ID = 20
FDS_SIDE_SIZE = 65500
FDS_SIDE_STRIDE = 64 * 1024
FDS_BIOS_CRCS = (0x5E607DCF, 0x4DF24A6C)  # the preferred first: Rev 1, and the Twin Famicom's
BLOCK = 64 * 1024  # erased several times faster than its 16 sectors
# watchdog scratch[0]: this script's runs leave HOST_MAGIC there, else the loader marks a standalone start
WATCHDOG_SCRATCH0 = {"rp2040": 0x4005800C, "rp2350": 0x400D800C}
HOST_MAGIC = 0x52484D4E  # "NMHR"
ZERO_SIZE = PAGE - 6 * 4 - INES_HEADER_SIZE
CACHED_ROM_HEADER = struct.Struct(f"<6I{ZERO_SIZE}x{INES_HEADER_SIZE}s")  # magic check seq extent size crc (zeros) ines_header
CONTROL_MAGIC = 0x43444D4E  # "NMDC"
CONTROL_VERSION = 6
CONTROL_FIELDS = """magic version status command sys_clock_khz voltage_mv frames flags
    capture_frame input_count speed overclock overclock_vblank scaling scanlines audio_output resolution from_state_size entry_addr xip_clkdiv xip_rxdelay
    frames_done frames_paused cycles_lo cycles_hi min_frame_cycles max_frame_cycles frames_shown uneven_frames output_lines late_lines unfinished_lines audio_underruns xip_accesses xip_hits video_hash
    audio_hash state_hash state_size capture_y state_chunk_size""".split()
INPUT_CAPACITY = 256
CHECKPOINT_CAPACITY = 32
OFFSET = {name: 4 * i for i, name in enumerate(CONTROL_FIELDS)}
OFFSET["error"] = 4 * len(CONTROL_FIELDS)
OFFSET["rom"] = OFFSET["error"] + 64
OFFSET["input"] = OFFSET["rom"] + CACHED_ROM_HEADER.size
OFFSET["checkpoints"] = OFFSET["input"] + 4 * INPUT_CAPACITY
OFFSET["capture"] = OFFSET["checkpoints"] + 8 * CHECKPOINT_CAPACITY
OFFSET["state_chunk"] = OFFSET["capture"]
STATE_CHUNK_SIZE = 4 * 256
CONTROL_SIZE = OFFSET["capture"] + STATE_CHUNK_SIZE
STATUS_READY, STATUS_RUNNING, STATUS_CAPTURE, STATUS_DONE, STATUS_ERROR, STATUS_ROM_MISSING = 1, 2, 3, 4, 5, 6
STATUS_STATE_IN, STATUS_STATE_OUT = 7, 8
COMMAND_RUN = 1
COMMAND_STOP = 2
FLAG_HASH_OUTPUT = 1
FLAG_REWRITE_ROM = 2
FLAG_LIVE = 4
FLAG_GAMEPAD = 8
FLAG_TO_STATE = 16
FLAG_NO_SPRITE_LIMIT = 32
FLAG_SD = 64
FLAG_HOME = 128
FLAG_QUIT_TO_HOME = 256
NO_CAPTURE = 0xFFFFFFFF
SCALINGS = ["pixel_perfect", "wide"]  # ScalingMode (ui/settings.hpp)
SCANLINE_MODES = ["off", "black", "dimmed"]  # ScanlineMode (dimmed is black on the RP2040)
AUDIO_OUTPUTS = ["hdmi", "i2s", "pwm"]  # AudioOutput
CHECKPOINT_FRAMES = 60

NTSC_FPS = 60.0988
BUTTON_LETTERS = "ABSTUDLRM"  # A B Select sTart Up Down Left Right, M: quick menu
INPUT_FRAME_SHIFT = 9


def flash_end(ocd, chip):
    """Where the flash ends, as probed (which turns XIP reads off on the RP2040, so they're enabled again)."""
    ocd.cmd("flash probe 0")
    enable_xip_reads(ocd, chip)
    return FLASH_BASE + int(ocd.cmd("dict get [lindex [flash list] 0] size"), 0)


def cached_rom_header(rom, seq=0, extent=0):
    """The header page of a cache entry, ending with the ROM's iNES header."""
    fields = (seq, extent, len(rom), zlib.crc32(rom[INES_HEADER_SIZE:]), rom[:INES_HEADER_SIZE])
    check = zlib.crc32(CACHED_ROM_HEADER.pack(0, 0, *fields)[8:])
    return CACHED_ROM_HEADER.pack(ROM_CACHE_MAGIC, check, *fields)


def write_nes20_db(ocd, db):
    """Writes the DB to flash, unless its header is there: written last, with the CRC of the rest."""
    if ocd.read_bytes(NES20_DB_BASE, nes20_db.HEADER.size) != db[:nes20_db.HEADER.size]:
        print(f"Writing the DB to flash at {NES20_DB_BASE:#x} ({sectors_of(len(db))} sectors)")
        write_header_last(ocd, NES20_DB_BASE, sectors_of(len(db)) * SECTOR, db[:PAGE], db[PAGE:])


def fds_image(data):
    """An .fds file as the iNES image mite runs, its sides padded, or None if it isn't one."""
    if data[:4] == b"FDS\x1a" and len(data) >= INES_HEADER_SIZE:
        offset, count = INES_HEADER_SIZE, (len(data) - INES_HEADER_SIZE) // FDS_SIDE_SIZE  # as the firmware: the file's whole sides
        count = count if count <= 255 else 0
    elif data[:15] == b"\x01*NINTENDO-HVC*" and len(data) % FDS_SIDE_SIZE == 0:
        offset, count = 0, len(data) // FDS_SIDE_SIZE
        count = count if count <= 255 else 0
    else:
        return None
    if count == 0:
        return None
    units = count * FDS_SIDE_STRIDE // 16384  # of PRG ROM
    header = bytes([0x4E, 0x45, 0x53, 0x1A, units & 0xFF, 0, (FDS_MAPPER_ID & 0x0F) << 4 | 0x01, (FDS_MAPPER_ID & 0xF0) | 0x08,
                    0, units >> 8, 0x09, 0x07, 0, 0, 0, 0])
    sides = (data[offset + i * FDS_SIDE_SIZE : offset + (i + 1) * FDS_SIDE_SIZE].ljust(FDS_SIDE_STRIDE, b"\0") for i in range(count))
    return header + b"".join(sides)


def fds_bios(rom_path):
    """The best known FDS BIOS among the .bin and .rom files next to the game, or fails."""
    folder = os.path.dirname(rom_path) or "."
    found = {}
    for name in os.listdir(folder):
        path = os.path.join(folder, name)
        if name.lower().endswith((".bin", ".rom")) and os.path.isfile(path) and os.path.getsize(path) == FDS_BIOS_SIZE:
            data = read_file(path, "FDS BIOS")
            if zlib.crc32(data) in FDS_BIOS_CRCS:
                found[FDS_BIOS_CRCS.index(zlib.crc32(data))] = data
    if not found:
        fail(f"No known FDS BIOS next to {rom_path}")
    return found[min(found)]


def rom_cache(ocd, cache_end):
    """Entries by address: (addr, seq, size, extent, crc). Needs XIP enabled."""
    entries = []
    addr = ROM_CACHE_BASE
    while addr < cache_end:
        if ocd.read32(addr, 1)[0] == ROM_CACHE_MAGIC:
            page = ocd.read_bytes(addr, PAGE)
            _, check, seq, extent, size, crc, _ = CACHED_ROM_HEADER.unpack(page)
            if (check == zlib.crc32(page[8:]) and extent and extent % SECTOR == 0 and addr + extent <= cache_end
                    and INES_HEADER_SIZE <= size and PAGE - INES_HEADER_SIZE + size <= extent):
                entries.append((addr, seq, size, extent, crc))
                addr += extent
                continue
        addr += SECTOR
    return entries


def program(ocd, addr, data):
    """Writes data to erased flash at addr."""
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "data.bin")
        with open(path, "wb") as f:
            f.write(data)
        ocd.cmd(f"flash write_bank 0 {{{path}}} {addr - FLASH_BASE:#x}")


def write_header_last(ocd, addr, size, header, rest):
    """Erases size bytes from addr, then writes the rest after the header page, and the header page,
    which makes the whole valid."""
    ocd.cmd(f"flash erase_address {addr:#x} {size:#x}")
    program(ocd, addr + PAGE, rest)
    program(ocd, addr, header)


def write_wireless_firmware(ocd, elf):
    """Writes the wireless chip firmware to its flash area (Bluetooth builds), unless its header is there."""
    if wireless := elf.wireless_firmware():
        addr, header, firmware = wireless
        if ocd.read_bytes(addr, PAGE) != header:
            size = sectors_of(PAGE + len(firmware)) * SECTOR
            print(f"Writing the wireless chip firmware to flash at {addr:#x} ({size // SECTOR} sectors)")
            write_header_last(ocd, addr, size, header, firmware)


def write_rom(ocd, rom, addr, extent, seq):
    """Writes a cache entry where the firmware reserved it."""
    print(f"Writing ROM to flash at {addr:#x} ({extent // SECTOR} sectors)")
    write_header_last(ocd, addr, extent, cached_rom_header(rom, seq, extent), rom[INES_HEADER_SIZE:])


def write_flash(ocd, addr, data, what):
    """Erases the sectors from addr and writes data there, unless it's there already."""
    if ocd.read_bytes(addr, len(data)) == data:
        return
    size = sectors_of(len(data)) * SECTOR
    print(f"Writing {what} to flash at {addr:#x} ({size // SECTOR} sectors)")
    ocd.cmd(f"flash erase_address {addr:#x} {size:#x}")
    program(ocd, addr, data)


def parse_input(text):
    """Same format as mite_headless --input: "BUTTONS FRAMES ...", e.g. "60 A6 54 TR10"."""
    words = []
    frame = 0
    buttons = 0
    for step in text.split():
        match = re.fullmatch(f"([{BUTTON_LETTERS}]*)([0-9]+)", step)
        if not match or int(match[2]) == 0:
            fail(f"Invalid input step {step}")
        value = sum(1 << i for i, letter in enumerate(BUTTON_LETTERS) if letter in match[1])
        if value != buttons:
            words.append(frame << INPUT_FRAME_SHIFT | value)
            buttons = value
        frame += int(match[2])
    if buttons != 0:
        words.append(frame << INPUT_FRAME_SHIFT)  # none held after the last step
    if len(words) > INPUT_CAPACITY:
        fail(f"More than {INPUT_CAPACITY} input changes")
    return words


def write_png(path, rows):
    """Writes ARGB8888 rows as RGB."""
    raw = b"".join(b"\0" + bytes(c for p in row for c in ((p >> 16) & 255, (p >> 8) & 255, p & 255)) for row in rows)

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    write_file(path, b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]), len(rows), 8, 2, 0, 0, 0))
               + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""), "capture")


class RttReader:
    """Prints the firmware's stdout and stderr (SEGGER RTT up buffer 0)."""

    def __init__(self, ocd, addr):
        self.ocd = ocd
        self.desc = addr + 24
        self.line = ""

    def poll(self):
        buf, size, wr, rd = self.ocd.read32(self.desc + 4, 4)
        if wr == rd:
            return
        if wr > rd:
            data = self.ocd.read_bytes(buf + rd, wr - rd)
        else:
            data = self.ocd.read_bytes(buf + rd, size - rd) + self.ocd.read_bytes(buf, wr)
        self.ocd.write32(self.desc + 16, [wr])
        self.line += data.decode(errors="replace")
        *lines, self.line = self.line.split("\n")
        for line in lines:
            print(f"  Device: {line}")


HEADLESS = paths.build("release") / "mite_headless"


def run_headless(args, frames):
    command = [HEADLESS, os.path.abspath(args.rom), "--frames", str(frames), "--output-hash", "--state-hash"]
    if args.input:
        command += ["--input", args.input]
    if args.overclock:
        command += ["--overclock", str(args.overclock)]
    if args.overclock_vblank:
        command += ["--overclock-vblank", str(args.overclock_vblank)]
    if args.no_sprite_limit:
        command += ["--no-sprite-limit"]
    if args.from_state:
        command += ["--from-state", os.path.abspath(args.from_state)]
    # from the DB's folder, as it reads the DB there: the one the board has
    result = subprocess.run(command, capture_output=True, text=True, cwd=os.path.dirname(nes20_db.PATH))
    if result.returncode not in (0, 1, 2):  # pass, fail, timeout: it ran
        errors = [line for line in result.stderr.splitlines() if not line.startswith("[I] ")]
        fail(f"mite_headless failed with exit code {result.returncode}: {' '.join(errors)}")
    hashes = {}
    state = None
    for line in result.stdout.splitlines():
        words = line.split()
        if words and words[0] == "HASH":
            hashes[int(words[1])] = (int(words[2], 16), int(words[3], 16))
        elif words and words[0] == "STATE":
            state = int(words[1], 16)
    return hashes, state


def build_elf(args, probe, name="mite_pico"):
    path = os.path.join(args.build, f"{name}.elf")
    elf = Elf(path)
    if elf.chip != probe.chip:
        fail(f"{path} is a {elf.chip} firmware, but its build is for a {probe.chip}")
    if name == "mite_pico":
        addr, size = elf.symbols.get("control_version", (0, 0))
        version, = struct.unpack("<I", elf.read(addr, 4)) if size == 4 else ("unknown",)
        if version != CONTROL_VERSION:
            fail(f"{path} is a build this script can't drive (control version {version}, expected {CONTROL_VERSION})")
    return elf


class NotStarted(Exception):
    pass


def boot(ocd, elf, loader_elf, standalone=False, force=False):
    """After a rescue reset, writes the loader and the program to flash where they changed (or anyway,
    even over something else, if forced), and starts them as at power-up: the loader copies the program
    to SRAM and starts it. Unless standalone, the firmware then waits for the host. Returns whether the
    program was written."""
    offset, loader, cold_text, header, data = installed_firmware(elf, loader_elf)
    if offset:
        fail(f"{loader_elf.path} is built for pico-bootLoader (MITE_PICO_BOOTLOADER), which installs and starts it")
    # The image's header page, written last, holds the CRCs of the rest and of the cold code: if it's
    # there, so are they, which spares reading them back over SWD.
    written = force or ocd.read_bytes(IMAGE_BASE, PAGE) != header
    if not written:
        write_flash(ocd, FLASH_BASE, loader, "the loader")
    else:
        first, = struct.unpack("<I", ocd.read_bytes(COLD_TEXT_BASE, 4))
        if first not in (COLD_TEXT_MAGIC, 0xFFFFFFFF) and not force:
            fail(f"Flash at {COLD_TEXT_BASE:#x} is used by something else (install --overwrite writes over it)")
        # one erase, in whole blocks where it can, up to a block's end after the image
        end = min((IMAGE_BASE + PAGE + len(data) + BLOCK - 1) // BLOCK * BLOCK, IMAGE_BASE + IMAGE_SIZE)
        print(f"Writing the loader, the cold code and the firmware to flash ({(end - FLASH_BASE) // 1024} KiB erased)")
        ocd.cmd(f"flash erase_address {FLASH_BASE:#x} {end - FLASH_BASE:#x}")
        program(ocd, FLASH_BASE, loader)
        if cold_text:
            program(ocd, COLD_TEXT_BASE, cold_text)
        program(ocd, IMAGE_BASE + PAGE, data)
        program(ocd, IMAGE_BASE, header)
    write_wireless_firmware(ocd, elf)
    ocd.write32(WATCHDOG_SCRATCH0[elf.chip], [0 if standalone else HOST_MAGIC])
    ocd.cmd("reset run")
    return written


def cmd_run(args, probe):
    elf = build_elf(args, probe)
    loader = build_elf(args, probe, "mite_loader")
    control, control_size = elf.symbol("device_control")
    if control_size != CONTROL_SIZE:
        fail(f"device_control is {control_size} bytes, expected {CONTROL_SIZE} (update this script)")
    rtt, _ = elf.symbol("_SEGGER_RTT")
    db = nes20_db_image()
    rom, bios = b"", None
    if args.rom:
        rom = read_file(args.rom, "ROM")
        if image := fds_image(rom):
            rom, bios = image, fds_bios(args.rom)
        elif rom[:4] != b"NES\x1a":
            fail(f"{args.rom} isn't an iNES ROM or FDS image")
        else:
            if (loaded := nes20_db.loader(db)(rom)) != rom:
                print("Header from the DB")
            rom = loaded
    inputs = parse_input(args.input or "")
    from_state = b""
    if args.from_state:
        from_state = read_file(args.from_state, "state")

    # Rescue reset, then boot the firmware. A missing ROM is written where the firmware reserved it, and
    # the firmware booted again. A firmware that doesn't start from flash, which only its header page
    # was checked against, is written again.
    missing, rom_written, force = None, False, False
    try:
        while True:
            with rescued(elf.chip, probe) as ocd:
                # Don't save and restore the RAM used by flash algorithms: the loader overwrites it.
                ocd.cmd("[target current] configure -work-area-backup 0")
                if missing:
                    write_rom(ocd, rom, *missing)
                    rom_written = True
                else:
                    if args.sd:  # only Home's SD card ROMs need it
                        write_nes20_db(ocd, db)
                    if bios:
                        write_flash(ocd, FDS_BIOS_BASE, bios, "the FDS BIOS")
                ocd.write32(control, [0] * 4)
                written = boot(ocd, elf, loader, force=force)
            try:
                missing = run_firmware(args, elf, control, rtt, cached_rom_header(rom) if rom else None, inputs, from_state,
                                       probe, rewrite=args.rewrite_rom and not rom_written)
            except NotStarted:
                if written:
                    fail("The firmware didn't start, right after being written to flash: the loader refused it, or it failed before setting up its control block")
                print("The firmware didn't start from flash, which another tool may have changed: writing it again")
                force = True
                continue
            if not missing:
                return
            if rom_written:
                fail("The ROM is still missing after writing it")
    finally:
        park(elf.chip, probe)


def pc_sampler(ocd, elf, pcs):
    """Returns a stand-in for time.sleep that adds core 0's PC to pcs every 10 ms or so, with a single read
    or a brief halt"""
    core = ocd.cmd("target current").strip()
    if elf.cpu == "rp2350-arm":
        sample = f"{core} read_memory 0xE000101C 32 1"  # DWT_PCSR, without halting
    else:
        # openocd halts and resumes a chip's cores together, and on RISC-V fails to resume the second
        ocd.cmd("foreach t [target names] { catch { $t smp off } }")
        sample = f"{core} arp_halt; {core} arp_waitstate halted 200; set pc [dict get [{core} get_reg pc] pc]; resume; set pc"

    def sleep_or_sample(seconds):
        end = time.time() + seconds
        while time.time() < end:
            pcs.append(int(ocd.cmd(sample), 0))
            time.sleep(0.01)
    return sleep_or_sample


def print_samples(elf, pcs):
    """The functions the PC was found in, by share (all of those sharing an address, for the mappers' slot)"""
    functions = [(value & ~1, (value & ~1) + size, name) for name, (value, size) in elf.symbols.items() if size]
    counts = Counter()
    for pc, n in Counter(pcs).items():
        counts[" or ".join(sorted(name for start, end, name in functions if start <= pc < end)) or "(no symbol)"] += n
    top = counts.most_common(15)
    names = subprocess.run([paths.TOOLCHAIN / "arm-none-eabi-c++filt"], input="\n".join(name for name, _ in top),
                           capture_output=True, text=True, check=True).stdout.splitlines()
    print(f"{len(pcs):,} samples of core 0's PC:")
    for name, (_, n) in zip(names, top):
        print(f"{100 * n / len(pcs):5.1f}% {name}")


def run_firmware(args, elf, control, rtt, rom_header, inputs, from_state, probe, rewrite):
    """Returns where to write the ROM (addr, extent, seq) if the cache doesn't have it. Without a ROM
    header, runs Home."""
    with OpenOcd(TARGETS[elf.cpu], probe) as ocd:
        field = lambda name: control + OFFSET[name]
        deadline = time.time() + 5
        while ocd.read32(field("magic"), 1)[0] != CONTROL_MAGIC:
            if time.time() > deadline:
                raise NotStarted
            time.sleep(0.05)

        ocd.write32(field("input"), inputs)
        if rom_header:
            ocd.write_bytes(field("rom"), rom_header)
        params = {
            "sys_clock_khz": round((args.clock or 0) * 1000),  # 0 for the output's
            "voltage_mv": round((args.voltage or 0) * 1000),
            "frames": args.frames,
            "flags": (FLAG_HASH_OUTPUT if args.verify else 0) | (FLAG_REWRITE_ROM if rewrite else 0)
            | (FLAG_LIVE if args.live else 0) | (FLAG_GAMEPAD if args.play else 0) | (FLAG_TO_STATE if args.to_state else 0)
            | (FLAG_NO_SPRITE_LIMIT if args.no_sprite_limit else 0) | (FLAG_SD if args.sd else 0)
            | (FLAG_HOME if not rom_header else 0) | (FLAG_QUIT_TO_HOME if args.play or not rom_header else 0),
            "capture_frame": args.capture[0] if args.capture else NO_CAPTURE, "input_count": len(inputs),
            "speed": int(args.speed),  # 0 for half
            "overclock": args.overclock,
            "overclock_vblank": args.overclock_vblank,
            "scaling": SCALINGS.index(args.scaling) + 1 if args.scaling else 0,
            "scanlines": SCANLINE_MODES.index(args.scanlines) + 1 if args.scanlines else 0,
            "audio_output": AUDIO_OUTPUTS.index(args.audio) + 1 if args.audio else 0,
            "resolution": 1 if args.hdmi_720p else 0,  # Resolution (ui/settings.hpp)
            "from_state_size": len(from_state),
        }
        for name, value in params.items():
            ocd.write32(field(name), [value])
        ocd.write32(field("command"), [COMMAND_RUN])

        pcs = []
        sleep_or_sample = pc_sampler(ocd, elf, pcs) if args.sample else time.sleep

        log = RttReader(ocd, rtt)
        capture = [None] * 240
        last_progress, last_frames = time.time(), -1
        from_state_sent, to_state = 0, b""
        streaming = False
        stop_requested = False
        if args.play:
            def request_stop(*_):
                nonlocal stop_requested
                stop_requested = True
                signal.signal(signal.SIGINT, signal.default_int_handler)  # a second Ctrl+C aborts
            signal.signal(signal.SIGINT, request_stop)
            print("Playing, Ctrl+C to stop")
        while True:
            # Polling over SWD shares the bus with the CPU: keep it infrequent, except while streaming a
            # capture or save state (the firmware waits for it).
            sleep_or_sample(0.01 if streaming else 0.25)
            streaming = False
            log.poll()
            if stop_requested:
                ocd.write32(field("command"), [COMMAND_STOP])
            status, frames_done = ocd.read32(field("status"), 1)[0], ocd.read32(field("frames_done"), 1)[0]
            if status in (STATUS_CAPTURE, STATUS_STATE_IN, STATUS_STATE_OUT):
                if status == STATUS_CAPTURE:
                    y = ocd.read32(field("capture_y"), 1)[0]
                    capture[y] = ocd.read32(field("capture"), 256)
                else:
                    size = ocd.read32(field("state_chunk_size"), 1)[0]
                    if status == STATUS_STATE_IN:
                        ocd.write_bytes(field("state_chunk"), from_state[from_state_sent : from_state_sent + size])
                        from_state_sent += size
                    else:
                        to_state += ocd.read_bytes(field("state_chunk"), size)
                ocd.write32(field("status"), [STATUS_RUNNING])
                last_progress = time.time()
                streaming = True
                continue
            if status in (STATUS_DONE, STATUS_ERROR, STATUS_ROM_MISSING):
                break
            if frames_done != last_frames:
                last_progress, last_frames = time.time(), frames_done
            elif time.time() - last_progress > 10:
                fail(f"No progress after {frames_done} frames")
        log.poll()
        if status == STATUS_ERROR:
            fail(ocd.read_bytes(field("error"), 64).split(b"\0")[0].decode())
        if status == STATUS_ROM_MISSING:
            _, _, seq, extent = ocd.read32(field("rom"), 4)
            return ocd.read32(field("entry_addr"), 1)[0], extent, seq
        if args.to_state and not to_state:
            print("No final state (stopped in Home)")
        elif args.to_state:
            write_file(args.to_state, to_state, "state")
            print(f"Saved the final state to {args.to_state} ({len(to_state)} bytes)")
        if args.play:
            late, unfinished = ocd.read32(field("late_lines"), 2)
            print(f"{late} late lines, {unfinished} unfinished")
            if pcs:
                print_samples(elf, pcs)
            return

        r = dict(zip(CONTROL_FIELDS, ocd.read32(control, len(CONTROL_FIELDS))))
        clock_hz = r["sys_clock_khz"] * 1000
        cycles = r["cycles_lo"] | r["cycles_hi"] << 32
        frames = r["frames_done"]
        paused = r["frames_paused"]  # in the menu, out of the cycle counts
        avg = cycles / max(frames - paused, 1)
        budget = clock_hz / NTSC_FPS
        print(f"{elf.cpu}, {clock_hz / 1e6:g} MHz, XIP EBh quad /{r['xip_clkdiv']} rxdelay {r['xip_rxdelay']}")
        print(f"{frames} frames{f' ({paused} paused)' if paused else ''}: {avg:,.0f} cycles/frame (min {r['min_frame_cycles']:,}, max {r['max_frame_cycles']:,}), "
              f"{100 * avg / budget:.1f}% of the NTSC frame time, {clock_hz / avg:.1f} fps")
        accesses, hits = r["xip_accesses"], r["xip_hits"]
        print(f"XIP cache: {accesses / frames:,.0f} accesses/frame, {(accesses - hits) / frames:,.0f} misses/frame, "
              f"{100 * hits / max(accesses, 1):.2f}% hits")
        if args.live:
            output_frames = r["output_lines"] / args.frame_lines
            print(f"{frames / output_frames:.2f} frames and {r['frames_shown'] / output_frames:.2f} shown per output frame "
                  f"(speed {args.speed:g}, {r['uneven_frames']} uneven), {r['late_lines']} late lines, {r['unfinished_lines']} unfinished, {r['audio_underruns']} audio underruns")
            print("(Timing excludes waiting for the video output)")
        if args.verify:
            print("(Timing includes output hashing)")
        if "profile_regions" in elf.symbols:  # src/emu/profile.hpp, only present if markers are placed
            addr, size = elf.symbol("profile_regions")
            for i, (region_cycles, calls, _) in enumerate(struct.iter_unpack("<QII", ocd.read_bytes(addr, size))):
                if calls:
                    print(f"Region {i}: {region_cycles / calls:,.0f} cycles/call, {calls / frames:,.1f} calls/frame, "
                          f"{100 * region_cycles / cycles:.1f}% of frame")
        if pcs:
            print_samples(elf, pcs)

        if args.capture:
            if None in capture:
                fail("Incomplete capture")
            write_png(args.capture[1], capture)
            print(f"Captured frame {args.capture[0]} to {args.capture[1]}")

        if args.verify:
            count = min(frames // CHECKPOINT_FRAMES, CHECKPOINT_CAPACITY)
            words = ocd.read32(field("checkpoints"), 2 * count)
            device = {CHECKPOINT_FRAMES * (i + 1): (words[2 * i], words[2 * i + 1]) for i in range(count)}
            device[frames] = (r["video_hash"], r["audio_hash"])
            expected, expected_state = run_headless(args, frames)
            hashes = 1 if args.live else 2
            for frame in sorted(device):
                if device[frame][:hashes] != (expected.get(frame) or ())[:hashes]:
                    fail(f"Output differs from the headless runner by frame {frame}")
            if r["state_hash"] != expected_state:
                fail("Final state differs from the headless runner")
            print("Output and final state match the headless runner")


def cmd_light_gun_test(args, probe):
    elf = build_elf(args, probe, "mite_light_gun_test")
    loader = build_elf(args, probe, "mite_loader")
    state, _ = elf.symbol("light_gun_test_state")
    rtt, _ = elf.symbol("_SEGGER_RTT")
    try:
        with rescued(elf.chip, probe) as ocd:
            ocd.cmd("[target current] configure -work-area-backup 0")
            ocd.write32(state, [0])
            boot(ocd, elf, loader)
        with OpenOcd(TARGETS[elf.cpu], probe) as ocd:
            log = RttReader(ocd, rtt)
            deadline = time.time() + 30
            while (current := ocd.read32(state, 1)[0]) != 2:
                if time.time() > deadline:
                    fail("The test didn't " + ("start" if current == 0 else "finish"))
                time.sleep(0.25)
                if current == 1:  # RTT set up
                    log.poll()
            log.poll()
    finally:
        park(elf.chip, probe)


def cmd_install(args, probe):
    elf = build_elf(args, probe)
    loader = build_elf(args, probe, "mite_loader")
    db = nes20_db_image()
    with rescued(elf.chip, probe) as ocd:
        ocd.cmd("[target current] configure -work-area-backup 0")
        write_nes20_db(ocd, db)
        print(f"Installing {elf.path}, and starting it")
        boot(ocd, elf, loader, standalone=True, force=args.overwrite)


def cmd_roms(args, probe):
    chip = probe.chip
    with rescued(chip, probe) as ocd:
        cache_end = flash_end(ocd, chip)
        entries = rom_cache(ocd, cache_end)
    used = sum(e[3] for e in entries)
    for addr, seq, size, extent, crc in entries:
        print(f"{addr:#010x}  seq {seq:<4}  {size:>8} bytes  CRC {crc:08X}")
    print(f"{len(entries)} ROMs, {used // 1024} of {(cache_end - ROM_CACHE_BASE) // 1024} KiB used")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    def add_play_options(parser, to_state_help):
        overclock = parser.add_mutually_exclusive_group()
        overclock.add_argument("--overclock", type=int, default=0, metavar="LINES",
                               help="extra CPU time per frame, in scanlines, e.g. 132 for 50%% more (default: 0)")
        overclock.add_argument("--overclock-vblank", type=int, default=0, metavar="LINES",
                               help="the same, after the vblank NMI instead of before it (default: 0)")
        parser.add_argument("--no-sprite-limit", action="store_true", help="draw up to 32 sprites per scanline instead of 8, against flicker")
        parser.add_argument("--scaling", choices=SCALINGS, help="how the picture fills the output's width")
        parser.add_argument("--scanlines", choices=SCANLINE_MODES, help="dark output rows between the NES lines")
        parser.add_argument("--audio", choices=AUDIO_OUTPUTS, help="the audio output, if the build offers it")
        parser.add_argument("--720p", dest="hdmi_720p", action="store_true", help="send HDMI at 1280x720 (HDMI from the RP2350's HSTX)")
        parser.add_argument("--from-state", metavar="PATH", help="start from a save state")
        parser.add_argument("--to-state", metavar="PATH", help=to_state_help)
        parser.add_argument("--sample", action="store_true", help="sample the PC of core 0 between polls, and print where it was")

    run = sub.add_parser("run", help="run a ROM, or Home without one")
    add_build_options(run, "boot")
    run.add_argument("rom", metavar="ROM", nargs="?")
    run.add_argument("--frames", type=int, default=600)
    run.add_argument("--input", help='controller 1 input, e.g. "60 T6", as mite_headless '
                     '(default: the game\'s in the test plan, as scripts/headless.py plays it; "" for none)')
    run.add_argument("--clock", type=float, help="system clock in MHz, up to the output maximum: 252 for HDMI from the PIO or an LCD, 288 for HDMI from the HSTX, or 315 for composite video (default: that)")
    run.add_argument("--voltage", type=float, help="core voltage, up to 1.30 V (default: 1.20)")
    run.add_argument("--live", action="store_true", help="show the video and play the audio on the build's output, at its pace (needs its clock)")
    run.add_argument("--speed", type=float, choices=[0.5, 1, 2, 3, 4], default=1,
                     help="live: 0.5 for half speed, or fast-forward: up to as many frames per output frame, "
                     "with the sound stretched to keep its pitch (default: 1)")
    add_play_options(run, "save the final state, e.g. as mite/store/<crc>/quick_save.mss for the SDL frontend (F4)")
    run.add_argument("--verify", action="store_true", help="compare the output with mite_headless")
    run.add_argument("--capture", nargs=2, metavar=("FRAME", "PNG"), help="capture a frame (counted from 0)")
    run.add_argument("--rewrite-rom", action="store_true", help="write the ROM to flash even if present")
    run.add_argument("--sd", action="store_true", help="use the SD card's settings and saves, as play does")
    run.set_defaults(play=False)
    play = sub.add_parser("play", help="play a ROM, or Home without one, with the USB and NES gamepads, on the video output")
    add_build_options(play, "boot")
    play.add_argument("rom", metavar="ROM", nargs="?")
    add_play_options(play, "save the state where play stopped")
    play.set_defaults(play=True, frames=0xFFFFFFFF, input=None, clock=None, voltage=None, live=True, speed=1, verify=False,
                      capture=None, rewrite_rom=False, sd=True)
    install = sub.add_parser("install", help="install the firmware in flash, to start at power-up, and start it")
    add_build_options(install, "install")
    install.add_argument("--overwrite", action="store_true", help="write over flash that holds something else")
    roms = sub.add_parser("roms", help="list the flash ROM cache")
    add_build_options(roms, "pick the board from")
    light_gun_test = sub.add_parser("light_gun_test", help="measure the light gun's light sensor against the LED in front of it")
    add_build_options(light_gun_test, "boot mite_light_gun_test from")
    args = parser.parse_args()
    args.build = paths.chosen_build(args)
    cache, probe = firmware_build(args.build, args.probe)
    output = cache.get("MITE_VIDEO_OUTPUT", "hdmi")
    args.frame_lines = FRAME_LINES["hdmi_720p" if output == "hdmi" and getattr(args, "hdmi_720p", False) else output]
    if args.command == "run" and args.capture:
        args.capture[0] = int(args.capture[0])
    if args.command == "run" and args.speed > 1 and (args.verify or args.capture):
        parser.error("--speed beyond 1 leaves frames out of --verify and --capture")
    if args.command == "run" and args.speed != 1:
        args.live = True
    if args.command in ("run", "play") and not args.rom and (args.verify or args.from_state or args.to_state or args.rewrite_rom):
        parser.error("--verify, --from-state, --to-state and --rewrite-rom need a ROM")
    if args.command in ("run", "play") and args.sample and (args.capture or args.from_state or args.to_state):
        parser.error("--sample doesn't work with --capture, --from-state or --to-state: their transfers pause the firmware")
    if args.command == "run" and args.sd and args.verify:
        parser.error("--verify compares with the default settings, not the SD card's")
    if args.command == "run" and args.rom and args.input is None:
        args.input = test_plan.input_of(test_plan.load_games(), args.rom)
    if args.command == "run" and args.verify and not os.path.exists(HEADLESS):
        fail(f"{HEADLESS} not found (build release)")
    # a closed terminal or a stopped task ends it as Ctrl+C does: the board parked, openocd closed
    for sig in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, signal.default_int_handler)
    probe_lock = lock_probe(probe)
    try:
        {"run": cmd_run, "play": cmd_run, "install": cmd_install, "roms": cmd_roms, "light_gun_test": cmd_light_gun_test}[args.command](args, probe)
    except KeyboardInterrupt:
        if args.command != "play":
            raise
    finally:
        os.close(probe_lock)


if __name__ == "__main__":
    main()
