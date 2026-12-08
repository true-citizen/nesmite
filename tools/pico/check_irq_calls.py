#!/usr/bin/env python3
"""Checks that the code marked to run from RAM (.time_critical: interrupt handlers, flash writes)
only calls code in RAM.

Flash writes leave interrupts on, and a handler that reaches flash during one crashes. The check
starts from each function in a .time_critical section in RAM (found in the linker map), where
MITE_IRQ_ON_CORE0 puts our handlers, and follows direct calls. It stops at panic, which halts
anyway. It doesn't check data: interrupt code mustn't read constants kept in flash either
(MITE_COLD_RODATA, string literals).
"""

import argparse
import bisect
import re
import subprocess
import sys

RAM = range(0x20000000, 0x30000000)
FLASH = range(0x10000000, 0x20000000)
ENDS = {"panic"}
HEADER_RE = re.compile(r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s")  # name, size, address
SYMBOL_RE = re.compile(r"^([0-9a-f]+) .{6}F \S+\t([0-9a-f]+) (.+)$")  # functions: address, size, name
# a direct branch (ARM b*, cbz, cbnz; RISC-V b*, j*, call, tail) and its target
BRANCH_RE = re.compile(r"^\s*([0-9a-f]+):\t(?:b|cbn?z|j|call|tail)\S*\t.*?\b([0-9a-f]+) <([^>+]+)>")
VENEER_RE = re.compile(r"__(.+)_veneer")  # an ARM long branch, to flash
WRAPPED_RE = re.compile(r"^( ?\.\S+)\n\s+(0x)", re.MULTILINE)  # a long section name, alone on its line
MARKED_RE = re.compile(r"^ \.time_critical\S*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) ", re.MULTILINE)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("objdump")
    parser.add_argument("elf")
    parser.add_argument("map", help="the firmware linker map")
    args = parser.parse_args()

    def run(*options):
        return subprocess.run([args.objdump, *options, args.elf], capture_output=True, text=True, check=True).stdout

    with open(args.map) as f:
        text = WRAPPED_RE.sub(r"\1 \2", f.read())
    text = text[text.index("Linker script and memory map") :]
    marked = [(int(m[1], 16), int(m[1], 16) + int(m[2], 16)) for m in MARKED_RE.finditer(text) if int(m[1], 16) in RAM]

    functions = {}  # address: (end, name)
    for m in map(SYMBOL_RE.match, run("-t").splitlines()):
        if m:
            address = int(m[1], 16) & ~1  # Thumb
            functions[address] = (address + int(m[2], 16), m[3])
    starts = sorted(functions)
    addresses = {name: address for address, (end, name) in functions.items()}
    sections = [m[1] for m in map(HEADER_RE.match, run("-h").splitlines()) if m and int(m[2], 16) and int(m[3], 16) in RAM]

    calls = {}  # caller: {(callee address, name)}
    for m in map(BRANCH_RE.match, run("-d", "--no-show-raw-insn", *(f"-j{s}" for s in sections)).splitlines()):
        if not m:
            continue
        i = bisect.bisect_right(starts, int(m[1], 16)) - 1
        if i < 0 or int(m[1], 16) >= functions[starts[i]][0]:
            continue  # outside functions, it's a table decoded as code
        target, name = int(m[2], 16), m[3]
        if (veneer := VENEER_RE.fullmatch(name)) and veneer[1] in addresses:
            target, name = addresses[veneer[1]], veneer[1]
        if target != starts[i]:
            calls.setdefault(starts[i], set()).add((target, name))

    roots = [(f, functions[f][1]) for f in starts if any(start <= f < end for start, end in marked)]
    if not roots:
        sys.exit(f"Error: No code marked to run from RAM in {args.map}")
    errors, seen = set(), set()
    while roots:
        function, path = roots.pop()
        if function in seen:
            continue
        seen.add(function)
        for target, name in calls.get(function, ()):
            if target in FLASH:
                errors.add(f"{path} calls {name}")
            elif target in functions and target in RAM and name not in ENDS:
                roots.append((target, f"{path} > {name}"))
    if errors:
        demangled = subprocess.run([args.objdump.replace("objdump", "c++filt")], input="\n".join(sorted(errors)), capture_output=True, text=True).stdout
        sys.exit("Error: Code marked to run from RAM calls flash:\n  " + demangled.replace("\n", "\n  "))


if __name__ == "__main__":
    main()
