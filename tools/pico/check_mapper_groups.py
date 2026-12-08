#!/usr/bin/env python3
"""Checks that each mapper function and vtable is in the group its name selects.

The linker only rejects references between groups. This also catches a
function folded into an identical one elsewhere, and a function or vtable left resident, taking RAM
for every game. A group with expansion audio must also end below the audio's buffer, which shares the
slot.
"""

import argparse
import fnmatch
import re
import subprocess
import sys

GROUP_RE = re.compile(r"(\.mapper_\w+)\s*\{\s*\*\(([^)]*)\)\s*\}")
SYMBOL_RE = re.compile(r"^[0-9a-f]+ .{7} (\S+)\t[0-9a-f]+ (_Z\S+)$")  # C++ names
SECTION_RE = re.compile(r"^\s*\d+ (\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s", re.MULTILINE)  # name, size, address


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("objdump")
    parser.add_argument("elf")
    parser.add_argument("script", help="mite_cold_text.incl")
    args = parser.parse_args()
    objdump, elf, script = args.objdump, args.elf, args.script
    with open(script) as f:
        groups = [(m[1], m[2].split()) for m in GROUP_RE.finditer(f.read())]
    if not groups:
        sys.exit(f"Error: No mapper groups in {script}")

    def selected_group(name):
        for group, patterns in groups:
            if any(fnmatch.fnmatchcase(".text." + name, p) for p in patterns):
                return group
        return None

    table = subprocess.run([objdump, "-t", elf], capture_output=True, text=True, check=True).stdout
    symbols = [m.groups() for m in map(SYMBOL_RE.match, table.splitlines()) if m]
    names = {group for group, _ in groups}

    errors = []
    for section, name in symbols:
        group = selected_group(name)
        if section in names and section != group:
            errors.append(f"{name} is in {section}, its name selects {group or 'no group'}")
        elif group and (section == ".text" or (section == ".rodata" and name.startswith("_ZTV"))):
            errors.append(f"{name} is resident, its name selects {group}")

    headers = subprocess.run([objdump, "-h", elf], capture_output=True, text=True, check=True).stdout
    sections = {m[1]: (int(m[3], 16), int(m[2], 16)) for m in SECTION_RE.finditer(headers)}
    buffer_start = sections[".expansion_audio_bss"][0]
    for group in sorted({section for section, name in symbols if section in names and "has_expansion_audio" in name}):
        start, size = sections[group]
        if start + size > buffer_start:
            errors.append(f"{group} has expansion audio and overlaps its buffer by {start + size - buffer_start} bytes")
    if errors:
        sys.exit("Error: Mapper groups:\n  " + "\n  ".join(errors))


if __name__ == "__main__":
    main()
