#!/usr/bin/env python3
"""Checks that the linker scripts still fit the third-party code they name.

The scripts in ld/ place SDK, PIO-USB, Bluetooth and FatFs functions by name. After an update, a renamed,
split or newly inlined function would silently stay where the default puts it: this fails when a
named section matches nothing in an object that's linked, or lands outside the output section that
lists it (taken by an earlier rule). It also fails when an SDK file that ld/sdk_overrides/ copies
no longer matches the copy, outside the one change made to it.
"""

import argparse
import fnmatch
import os
import re
import sys

# copy in ld/sdk_overrides/: the original in the SDK, and the change as (pattern, original text)
COPIES = {
    "rp2350/section_no_flash_text.incl": (
        "src/rp2_common/pico_standard_link/script_include/section_no_flash_text.incl",
        (r"\*\(EXCLUDE_FILE\([^)]*\) \.text\*\)", "*(.text*)"),
    ),
}
CODE = (".text.", ".time_critical.")  # the section of a function
COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
OUTPUT_RE = re.compile(r"^\s*(\.\w+)[^\n{}]*:\s*$", re.MULTILINE)  # the header of an output section
INPUT_RE = re.compile(r"(\S+)\(([^()]*)\)")  # an object pattern and its sections
WRAPPED_RE = re.compile(r"^( ?\.\S+)\n\s+(0x)", re.MULTILINE)  # a long section name, alone on its line
MAP_OUTPUT_RE = re.compile(r"^(\.\S+)")
MAP_INPUT_RE = re.compile(r"^ (\.\S+)\s+0x[0-9a-f]+\s+0x[0-9a-f]+ (\S+)")  # section, address, size, object


def read(path):
    with open(path) as f:
        return f.read()


def strip(script):
    return COMMENT_RE.sub("", script)


def named(section):
    """A pattern naming functions or data, not every section of a kind (.text, .text.*)"""
    return section.startswith(".") and section.count(".") > 1 and not section.endswith(".*")


def map_sections(path):
    """The input sections as (section, object, output section), None for the discarded ones"""
    text = WRAPPED_RE.sub(r"\1 \2", read(path))
    discarded = text[text.index("Discarded input sections") : text.index("Memory Configuration")]
    sections = [(m[1], m[2], None) for m in map(MAP_INPUT_RE.match, discarded.splitlines()) if m]
    output = None
    for line in text[text.index("Linker script and memory map") :].splitlines():
        if m := MAP_OUTPUT_RE.match(line):
            output = m[1]
        elif m := MAP_INPUT_RE.match(line):
            sections.append((m[1], m[2], output))
    return sections


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("map", help="the firmware linker map")
    parser.add_argument("ld", help="src/platform/pico/ld")
    parser.add_argument("sdk", help="the Pico SDK")
    args = parser.parse_args()
    sections = map_sections(args.map)

    errors = []
    for name in sorted(os.listdir(args.ld)):
        if not name.endswith(".incl") or name.startswith("mite_"):
            continue
        script = strip(read(os.path.join(args.ld, name)))
        # included in .cold_text, unless the script has output sections of its own
        outputs = [(m.start(), m[1]) for m in OUTPUT_RE.finditer(script)]
        for m in INPUT_RE.finditer(script):
            expected = next((out for start, out in reversed(outputs) if start < m.start()), ".cold_text")
            linked = [(section, out) for section, obj, out in sections if fnmatch.fnmatchcase(obj, m[1])]
            # skipped where the build leaves the objects out, or their code (an unused driver)
            if not any(section.startswith(CODE) for section, out in linked):
                continue
            for pattern in filter(named, m[2].split()):
                hits = {out for section, out in linked if fnmatch.fnmatchcase(section, pattern)}
                elsewhere = sorted(hits - {expected, None})  # None: discarded, unused
                if not hits:
                    errors.append(f"{name}: {m[1]}({pattern}) matches nothing")
                elif elsewhere:
                    errors.append(f"{name}: {m[1]}({pattern}) is in {', '.join(elsewhere)}, not {expected}")

    def tokens(text):
        return " ".join(strip(text).split())

    for copy, (original, (pattern, replacement)) in COPIES.items():
        ours = re.sub(pattern, replacement, tokens(read(os.path.join(args.ld, "sdk_overrides", copy))))
        if ours != tokens(read(os.path.join(args.sdk, original))):
            errors.append(f"sdk_overrides/{copy} no longer matches {original} in the SDK")

    if errors:
        sys.exit("Error: The linker scripts don't fit the code they name:\n  " + "\n  ".join(errors))


if __name__ == "__main__":
    main()
