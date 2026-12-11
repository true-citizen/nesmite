# Testing

The tests run on the PC, with `mite_headless` ([pc.md](pc.md)): test ROMs that judge themselves, and
games played by scripted inputs, whose output is compared between two builds. A board run then
measures the speed ([device.md](device.md)). [GUIDELINES.md](../../GUIDELINES.md#validation) says
which tests a change needs, and [compatibility.md](compatibility.md) lists the results.


## Setup

The tests play ROMs, which stay out of the repo, as does the list of games they play. Where they and
the tests' other files go:

| Folder | Holds |
| --- | --- |
| `../roms/` | The ROMs, in any folders: games are found by file name |
| `../roms/nes_test_roms/` | The [nes_test_roms](https://github.com/christopherpow/nes_test_roms) collection, with the patched copies that `scripts/patch_test_roms.py` adds |
| `private/test_plan/` | Which games the tests play, and how. It's your own, ignored by git (`scripts/lib/test_plan.py` has its format) |
| `../mite_run/` | Where the PC programs and the tests run: saves, settings and a copy of `nes20.db` |
| `../mite_triage/` | `scripts/triage.py`'s pictures and page |

The test plan holds `games.yaml`, with each game's input and status, and a list of games per test:
`regression.txt`, `save_state.txt`, `battery.txt` and `scenes.txt`. A game missing from `../roms/`
is reported and skipped, so `scripts/precommit.sh` runs without the games. It needs the test ROMs,
PyYAML (for `test_plan.py`), numpy (for `test_audio.py`), and `llvm-dwarfdump` and `c++filt` (for
`check_hot_inlining.py`).


## The tests

Every script takes `--help`.

| Script | Checks |
| --- | --- |
| `precommit.sh` | What a commit needs, going by what changed: the builds, the hot layout, and for a change to the core, the test ROMs and save states |
| `test_roms.py` | The test ROMs pass: CPU and PPU, APU, mappers (`--area` picks some) |
| `test_save_state.py` | Saving and loading a state doesn't change emulation: the CPU, PPU and APU test ROMs with a save, reset and load after every frame, and a game per mapper |
| `test_battery.py` | Battery RAM survives a power cycle |
| `test_identical.py` | Two builds give the same video, audio and final state, on the regression games and every test ROM |
| `test_audio.py` | Two builds give the same audio, on the regression games and the audio test ROMs. It reports how far the samples differ |
| `test_hot_layout.sh` | Hot code doesn't depend on where the toolchain puts other data, and leaves no inlining choice to GCC ([performance.md](performance.md#data-placement)) |
| `test_composite.sh`, `compare_composite.sh` | The composite signal's colors, against models ([composite_output.md](composite_output.md#evidence)) |
| `test_crt.sh` | The PC's CRT picture, against the same model ([crt_simulation.md](crt_simulation.md#validation)) |
| `test_vrc7.sh` | The VRC7's sound, against emu2413 |
| `triage.py` | Which games show a blank screen ([Triage](#triage)) |

`mite_headless` runs a ROM and prints `PASS`, `FAIL` or `TIMEOUT`. It understands the test ROMs'
`$6000` result protocol, matches text on the screen, presses buttons on a schedule (`--input`),
captures frames and records the audio. Its `--help` has the details.
`scripts/headless.py ROM [options]` runs it as the tests do: the release build's, from
`../mite_run`, with the game's input.

### Comparing two builds

`scripts/build_reference.sh [commit] [build's name]` builds a commit in a folder of its own and
prints that folder, for the scripts that compare. Builds use ccache when it's installed, so a
reference compiles only what differs from builds already made:

```sh
scripts/test_identical.py "$(scripts/build_reference.sh)"
```

A refactor or an optimization must come out identical. A change meant to alter the output shows
which ROMs it touches.


## Scripted play

A game left on its title screen exercises little of the emulator. So `test_identical.py`,
`test_audio.py` and `test_save_state.py` play each game for 40 seconds, with the buttons of its
`input` in `games.yaml`. An input is a list of steps, as `mite_headless --input` takes them:
`60 T6 54 TR10` waits 60 frames, holds Start for 6, waits 54, then holds Start and Right for 10.

Games without an input get a default one (`scripts/lib/test_plan.py`). It waits a second, mashes
Start and A through the title and menus, then moves right and up with A and B, and pauses for a
while. Each of its parts has a reason:

* The wait is for games that hang when Start is held as they start (Labi Xiao Xin II, Poker
  Jingling).
* Start is pressed in pairs, so that a game that's already playing pauses and resumes.
* Up alternates with Right, so that maps don't stop the player.

The default reached gameplay in about half the games sampled. The others stopped at name entries
(Final Fantasy, Zelda), on menus (Micro Machines), or paused (Tetris by Tengen). They need their own
input.

### Recording an input

In `mite`, Ctrl+Shift+R power cycles the game and records controller 1 as its input. The recording
ends after 40 seconds, or at the quick menu's Quit, and is saved through `scripts/triage.py`, which
alone reads and writes `games.yaml`. Ctrl+Shift+P plays the game's input back the same way, to
review it, with the controllers ignored until it ends.

* Pressing Ctrl+Shift+R again starts over.
* Anything the test couldn't replay drops the recording: a reset, a loaded state, overclocking, the
  light gun, controller 2, or closing the window. The same events stop a playback.
* Like the test, a recording starts with blank battery RAM, or with the `.sav` beside the ROM
  ([architecture.md](architecture.md#battery-ram)). So the game's own save file isn't read, and
  isn't written until the game is opened again.
* An input that opens the quick menu (`M`) only plays in `mite_headless`.


## Triage

A game that shows nothing has gone wrong: a bad dump, a wrong header or an emulation bug.
`scripts/triage.py check [DIR]` finds such games. It runs each game under the folder (`../roms/` by
default) for 10 seconds, with its input, and fails it if fewer than 10 frames after the first second
have more than one color.

* The first second may hold garbage, and a game that doesn't run may still flash a glitch, as the
  Crazy Climber mapper hack does once.
* The color may change, as in a fade.
* Some games stay black for a few seconds before their title (Akagawa Jirou no Yuurei Ressha).

`games.yaml` keeps an entry per game, by the file's checksum, under the first file name found. A
game is checked once, and again after a fix: with `--all`, or `--match '*Mario*'` for those whose
name matches. `triage.py failing` lists the games that fail and aren't waived. A game's `status` is
one of:

| Status | Meaning |
| --- | --- |
| `ok`, `fail` | Shows something, or a blank screen |
| `unsupported` | Refused by the emulator, such as a PAL game |
| `waived` | Set by hand, for a failure that's tolerated. It's kept while the game fails, and a `comment` can say why |
| `unchecked` | Its input was recorded since the last check, and the next run checks it. Saving a recording doesn't check the game, so that `mite` needs no `mite_headless` build |

Every run also notes each game's mapper and timing from its header, as the emulator reads it, so
that they follow a new header database. The timing is the console the game expects, not where it was
sold. NTSC covers both the Famicom and the American NES, which headers don't tell apart. The timing
of the Dendy, a Russian Famicom clone, is also that of most Chinese pirate games.

### Pictures

A check also saves the game's picture in `../mite_triage/pics/`, as an animated PNG of the last
frame of each half second. The last frame alone was often blank, as the input's Start had faded the
screen out.

`triage.py browse` opens `../mite_triage/index.html`, which shows the pictures in a grid with each
game's name, mapper, timing and status, filtered as you type. A picture shows at a glance whether a
game reached gameplay, or a failure's garbage. The page is written from `scripts/triage.html` with
the list's data inside, as browsers don't let a local page read other files.


## Looking at frames

To see what a game draws, capture frames with `mite_headless --capture FRAME PATH` (repeatable, as
PPM images), and combine them with ImageMagick's `montage`.


## Changes that must not change the output

Skipping work is what makes the core fast, and each shortcut must be invisible to the game
([architecture.md](architecture.md)). These runs check the riskiest ones.

**The cycle budget and device skipping.** Compare with a reference build whose `can_skip_devices()`
returns `false`: `test_identical.py` must report every ROM identical. Don't also force the budget to
0 in the reference. That moves where `cpu_steps()` stops, so the final state and the reset tests
would differ.

**Hidden frames.** Compare with the previous commit while showing only some frames, or none:

```sh
ref="$(scripts/build_reference.sh)"
scripts/test_identical.py "$ref" -- --show-every 4
scripts/test_identical.py "$ref" -- --show-every 0
```

Then compare the build with itself, to check that the frames shown, the audio and the final state
match a fully drawn run:

```sh
scripts/test_identical.py --draw-every 4 ../mite_build_release ../mite_build_release
```

**Mappers with timers.** Run their games with `--show-every` and with `--overclock`, which pauses
the timers.

**The APU.** `test_audio.py` against a reference build: a change meant to be exact must give
identical samples everywhere. Changes that are meant to be heard are judged by ear, from `--wav`
recordings:

* `apu_mixer/*` against `apu_mixer_recordings/`
* `volume_tests/volumes.nes` (`--input "60 A6"`) against its recordings
* `dmc_tests/*`

A state loaded mid-sound can click, which `--round-trip` with `--wav` lets you hear.


## On a board

The core is the same code as on the PC, so a board run is for measuring speed.
`device.py run --verify` can still compare the board's video, audio and final state with
`mite_headless`'s ([device.md](device.md#usage)).
