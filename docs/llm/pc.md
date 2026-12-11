# The PC build

The boards are the target, but developing on them is slow: every run goes through a debug probe, and
a crash leaves little to inspect. The PC build runs the same core, so most work is done and tested
there first ([testing.md](testing.md)). It has two programs: `mite` plays a game in a window (SDL3),
and `mite_headless` runs one without a window, for test ROMs and scripted runs.

The PC's speed says little about the boards' ([performance.md](performance.md)).


## Building

Requirements:

* CMake 3.25+, Ninja and Python 3
* GCC or Clang with C++20 support (MinGW-w64 on Windows)
* SDL 3.4+ development files (`sdl3` on Arch, `libsdl3-dev` on newer Debian and Ubuntu). Without
  them, only `mite_headless` builds. Where no SDL 3.4 is packaged (Debian 13, Ubuntu 24.04,
  Windows), build or download one, and add `-DCMAKE_PREFIX_PATH=<its folder>` to the first command.

```sh
cmake --preset release
cmake --build --preset release
```

The build goes next to the source folder, in `../mite_build_<preset>/`. The other presets are
`debug` and `checked` (optimized, with asserts). `debug` still optimizes the CRT decoder, which
would otherwise cap fast-forward. x86-64 builds target x86-64-v3 (AVX2). `scripts/build.sh` builds
them all in parallel, along with a set of firmware builds
([boards.md](boards.md#building-for-a-board)).


## Running

```sh
cd ../mite_run
../mite_build_release/mite path/to/game.nes
```

Both programs use the current folder as the board uses its SD card ([storage.md](storage.md#files)),
and need a copy of `assets/nes20.db` there, which corrects ROM headers
([compatibility.md](compatibility.md#header-database)). So run them from `../mite_run/`, which all
builds share: `scripts/build.sh` creates it and keeps its `nes20.db` up to date.

* **Settings and saves** go to `mite/` in that folder. The command line overrides the settings for
  the run.
* **Without a ROM**, `mite` shows Home, with the ROMs of `../roms/`. A ROM dropped on the window
  starts.
* **Famicom Disk System games** (`.fds`) need the console's BIOS, which `mite` imports from the
  game's folder the first time ([architecture.md](architecture.md#famicom-disk-system)).
* **Options.** `--help` lists them, such as `--overclock` and `--overclock-vblank` (more CPU time
  per frame, against slowdown) and `--no-sprite-limit` (against flicker).

When the window is at least 1080 pixels tall, the picture looks like a NES on a CRT TV
([crt_simulation.md](crt_simulation.md)).


## Keys

| Key | Action |
| --- | --- |
| W / A / S / D | D-pad |
| Keypad 5 / Keypad 4 | A / B |
| X / Z | Start / Select |
| Esc | Quick menu |
| Ctrl+1 to Ctrl+9 | Window size, 1x to 9x the picture's native size, as far as it fits. 2x at start |
| F11 | Toggle fullscreen |
| Tab | Toggle uncapped frame rate |
| Keypad + / Keypad - | Speed up / down, from 0.5x to 4x, sound included |
| Space | Hold for 4x speed |
| M | Toggle mute |
| F12 | Save the picture as shown, menus included and cropped borders left out, as `screenshots/<ROM's name> (<n>).png`, or `Home (<n>).png` in Home |
| F2 / F4 | Quick save / load |
| R / Shift+R | Reset / power cycle |
| Ctrl+Shift+R | Power cycle, and record controller 1 as the game's test input ([testing.md](testing.md#scripted-play)) |
| Ctrl+Shift+P | Power cycle, and play the game's test input back |

F2, F4 and R do nothing while the quick menu is open, so that the game behind it stays as shown.

The keyboard plays controller 1. Each gamepad takes the lowest free slot, controller 1 or 2, until
it's unplugged, with the same buttons as on the boards ([peripherals.md](peripherals.md#buttons)).
Start works as a modifier key on controller 1 ([ui.md](ui.md#shortcuts)).


## Light gun

The mouse is the [light gun](peripherals.md#light-gun). A left click on the picture plugs it into
port 2, and a right click, or any input from controller 2's gamepad, plugs the gamepad back. The
left button is the trigger.

The gun sees the pixel under the pointer as on a CRT: from when its line is drawn until about 16
lines later, when a real gun's sensor lets go. Uncapped mode skips drawing most frames, so the gun
sees nothing then.
