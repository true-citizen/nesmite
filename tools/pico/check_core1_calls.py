#!/usr/bin/env python3
"""Checks that the core 1 code (in .scratch_x and the audio feed slot) only branches within it.

A call into core 0's banks (e.g. a memset or a division GCC emitted, through the SDK wrappers)
contends with core 0, and can make the output lines late. The linker's NOCROSSREFS misses the
wrapped functions. Indirect calls aren't checked (core 1 makes none).
"""

import argparse
import re
import subprocess
import sys

SECTIONS = re.compile(r"\.scratch_x$|\.audio_feed_")
HEADER_RE = re.compile(r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s")  # name, size, address
SYMBOL_RE = re.compile(r"^([0-9a-f]+) .{6}F (\S+)\t([0-9a-f]+) (.+)$")  # functions
# a direct branch (ARM b*, cbz, cbnz; RISC-V b*, j, jal, call, tail) and its target
BRANCH_RE = re.compile(r"^\s*([0-9a-f]+):\t(?:b|cbn?z|j|call|tail)\S*\t(?:.*[ ,])?([0-9a-f]+) <([^>]+)>")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("objdump")
    parser.add_argument("elf")
    args = parser.parse_args()
    objdump, elf = args.objdump, args.elf

    def run(*args):
        return subprocess.run([objdump, *args, elf], capture_output=True, text=True, check=True).stdout

    sections = {m[1]: (int(m[3], 16), int(m[3], 16) + int(m[2], 16)) for m in map(HEADER_RE.match, run("-h").splitlines()) if m and SECTIONS.match(m[1])}
    if ".scratch_x" not in sections:
        sys.exit(f"Error: No .scratch_x section in {elf}")
    functions = []  # (section, start, end, name): the sections in the slot share their addresses
    for m in map(SYMBOL_RE.match, run("-t", "-C").splitlines()):
        if m and m[2] in sections:
            address = int(m[1], 16)
            functions.append((m[2], address, address + int(m[3], 16), m[4]))

    errors = set()
    section = None
    for line in run("-d", "-C", "--no-show-raw-insn", *(f"-j{s}" for s in sections)).splitlines():
        if line.startswith("Disassembly of section "):
            section = line[23:-1]
        m = BRANCH_RE.match(line)
        if not m or any(start <= int(m[2], 16) < end for start, end in sections.values()):
            continue
        # outside functions, it's a table decoded as code
        address = int(m[1], 16)
        caller = next((name for s, first, last, name in functions if s == section and first <= address < last), None)
        if caller:
            errors.add(f"{caller} calls {m[3]}")
    if errors:
        sys.exit("Error: Core 1 code calls outside its sections:\n  " + "\n  ".join(sorted(errors)))


if __name__ == "__main__":
    main()
