"""The test plan: which games the tests play, and how. It names games by file name only, and stays
out of the repo, as the games do (see docs/llm/testing.md).

private/test_plan/ holds games.yaml (each game's input and status, kept by scripts/triage.py) and the
lists, LIST.txt: a game per line, its file name and the fields the list's test takes, separated by
"|" (a line starting with "#" is a comment). Games are looked up by file name under ../roms/, at any
depth (but not in nes_test_roms/, whose test ROMs the scripts name by path). A list that's missing,
or a game that's not found, is reported and skipped.
"""

import sys
import zlib
from pathlib import Path

import yaml

from .paths import PLAN, REPO, ROMS, TEST_ROMS

GAMES = PLAN / "games.yaml"


# After a second (some games hang if Start is held as they start), Start (twice, so that a game already
# playing pauses and resumes) and A through the title and menus, then Right and Up in turn with A and B,
# pausing for a while
def default_input():
    right = ["RA6", "R9", "RB6", "R9"] * 4
    up = ["UA6", "U9", "UB6", "U9"] * 4
    return " ".join(["60"] + ["T6", "24", "T6", "39", "A6", "69"] * 8 + (right + up) * 4 + ["T6", "114", "T6", "54"] + right)


DEFAULT_INPUT = default_input()


def checksum(path):
    return f"{zlib.crc32(Path(path).read_bytes()):08X}"


# games.yaml's entries, by checksum
def load_games():
    if not GAMES.exists():
        return {}
    # libyaml's loader, where PyYAML has it, reads it in a tenth of the time
    rows = yaml.load(GAMES.read_text(), Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader))
    return {row["checksum"]: row for row in rows or []}


def game_files():
    """Each file under ROMS by its name, test ROMs left out"""
    files = {}
    for path in sorted(ROMS.rglob("*")):
        if path.suffix.lower() in (".nes", ".fds") and TEST_ROMS not in path.parents:
            files.setdefault(path.name, path)
    return files


def input_of(games, path):
    """The game's input in games.yaml (as load_games gives it), or else the default."""
    return games.get(checksum(path), {}).get("input", DEFAULT_INPUT)


def name(path):
    """A ROM's path under ROMS, for reports."""
    return str(Path(path).relative_to(ROMS)) if ROMS in Path(path).parents else str(path)


def test_roms():
    return sorted(TEST_ROMS.rglob("*.nes"))


def played(list_name):
    """A list's games, each with its path, its other fields and its input."""
    games = load_games()
    return [(path, fields, input_of(games, path)) for path, fields in entries(list_name)]


def entries(name):
    """A list's games: the path of each found, with its other fields"""
    path = PLAN / f"{name}.txt"
    if not path.exists():
        print(f"No {path.relative_to(REPO)}: its games are skipped", file=sys.stderr)
        return []
    files = game_files()
    found, missing = [], []
    for line in path.read_text().splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            file, *fields = line.split("|")
            if file in files:
                found.append((files[file], fields))
            else:
                missing.append(file)
    if missing:
        print(f"Skipped {len(missing)} games of {path.name} not found in {ROMS}:", file=sys.stderr)
        for file in missing:
            print(f"  {file}", file=sys.stderr)
    return found
