# Guidelines

NESmite aims for speed on microcontrollers and compatibility with practically all NES and Famicom
games released during the console's lifetime. Its timing is cycle-accurate where games depend on it,
but it doesn't reproduce every hardware quirk. PAL games aren't supported, and Dendy games run at 60
Hz. Homebrew games run as far as the boards' RAM allows.

The targets are the RP2040 and RP2350, including the RP2350's RISC-V cores: building for both
architectures catches slow code that one compiler hides, and should ease a port to the ESP32. The PC
build is for development and testing: its speed says little about the boards, which have no branch
prediction or out-of-order execution.


## Docs

The developer docs are in `docs/llm/`, starting with `architecture.md`. The code is the source of
truth: the docs cover process, architecture, important quirks and, where it would inform an
implementation, history.

| Page | Covers |
| --- | --- |
| `architecture.md` | The core: timing, memory, PPU, mappers, save states, battery RAM |
| `apu.md` | The APU's timing and sound, expansion audio, and how frontends drain it |
| `performance.md` | What keeps it fast, what was tried and failed, ideas |
| `compatibility.md` | The header database, the tested games by mapper, the test ROMs' results |
| `pc.md` | The PC build: building, running, keys |
| `testing.md` | The test setup and scripts, scripted play, triage, runs for risky changes |
| `crt_simulation.md` | The PC's NES-on-a-CRT picture: decoder, tube, presets |
| `boards.md` | The supported boards, building for one, releases, pins |
| `device.md` | Running `device.py`: the debug probe, commands, measuring |
| `firmware.md` | The two cores and their frame buffer, RAM and flash layout, startup, talking to the PC |
| `peripherals.md` | What plugs into the board: USB and NES gamepads, the light gun |
| `storage.md` | Files, saves and settings, the SD card, the ROM cache |
| `hdmi_output.md` | HDMI output: signal, encoding, sound, deadline, lessons |
| `composite_output.md` | Composite output: signal, design decisions, evidence |
| `lcd_output.md` | LCD output: avoiding tearing, SPI, limits |
| `audio_output.md` | How the PC and the board play the sound: the board's queue, I2S and PWM |
| `fast_forward.md` | Fast-forward and half speed, with the sound's time stretch |
| `ui.md` | Menus and Home: behavior, look, design (font in `tools/ui/`) |

`docs/setup/` is for players, linked from the README: each board's setup, and the circuits they
share, with photos in `docs/setup/photos/`. `docs/images/` has pictures for the README and the docs.

When writing them:

* Start with the problem and why, then how, in short, plain sentences with concrete examples. Define
  terms on first use.
* Keep a number only when it justifies a decision, and round it: measurements go stale. Keep history
  only when it explains a choice.
* Name the hardware a result was seen on by kind (a TV, a scaler, a desktop GPU), not by brand or
  model, unless readers need the model (a board that isn't supported, a gamepad that doesn't work).
  Record a display or signal problem only once swapping the cables and adapters has ruled them out.
* Write a pin as the board labels it (3V3, 3.3V, VBUS) and a voltage with a space (3.3 V, 5 V).
* Don't restate the code (value lists, UI strings, figures in headers): point to the file.
* Check every claim against the code, and run `scripts/check_doc_links.py`.
* The setup pages use plain words and no code, and give only what a setup needs. A board's page may
  be a player's first wiring, so it maps every input to its pins on a diagram of its header, with
  pin numbers and GPIO labels. A circuit's page (composite video, I2S, PWM) is for experienced
  builders and PCB designers: it names its inputs and gives the parts and a schematic. The pages'
  pin numbers and file names restate the board files and `scripts/release.sh`: update them together.


## Conventions

* The emulator's user-visible name is NESmite (README title, window title, messages); `mite` is its
  short form in code and paths.
* Name boards exactly (RP2040-PiZero, RP2350-PiZero, Raspberry Pi Pico). A chip (RP2040, RP2350) is
  not a board: say which one a claim is about. A game cartridge's board is its PCB, as NesCartDB
  calls it.
* Files, folders, CMake targets and presets use underscores (`nes_gamepad.hpp`, `mite_headless`,
  `../mite_build_release`). Dashes only where an external tool requires them.
* Format the code with `scripts/clang_format.sh` and the docs with `scripts/format_docs.py`.
* Wrap commit messages at 100 characters.
* `scripts/` holds what a person runs, with the Python modules the scripts share in `scripts/lib/`,
  and `tools/` what the build runs and what the scripts compile or source.

### Style

* Avoid chained or stacked possessives: prefer a compound noun ("the DMC start") or "of".


## Build and run

* Builds are out of tree, in `../mite_build_<name>/`: the PC's are the CMake presets `debug`,
  `release` and `checked` (optimized with asserts), and a firmware's name gives its board and
  outputs (`docs/llm/boards.md`). `scripts/build.sh` builds them, and `scripts/clean.sh` removes
  their outputs.
* Run the PC programs from `../mite_run/`, where `scripts/build.sh` keeps a copy of
  `assets/nes20.db`, e.g. `cd ../mite_run && ../mite_build_release/mite game.nes`. Home lists the
  ROMs in `../roms/`. The tests' setup is in `docs/llm/testing.md`.
* `scripts/device.py run <build> <rom>` measures cycles per frame on a board (see
  `docs/llm/device.md`). That's what a board run is for: the core is the same code as on the PC, so
  its output needs no checking there, and `--verify`'s hashing inflates the timing.
* Don't exceed 1.3 V on the RP2040 / RP2350 CPU unless explicitly requested. We usually stay at 1.2
  V, which has been stable at 252 / 315 MHz on all boards tested so far.


## Validation

Test what a change can break, without repeating work: on the PC first, with short runs, and on a
board for a final check. Before committing a behavior change, run `scripts/precommit.sh`. The other
`scripts/test_*` cover specific areas. What they don't tell you:

* If emulator behavior was modified and output shouldn't change (refactor, optimization), run
  `scripts/test_identical.py "$(scripts/build_reference.sh)"`. If the change touches the CPU's cycle
  budget, device skipping or hidden frames, it may require special testing as described in
  docs/llm/testing.md.
* A new hot function belongs in `test_hot_layout.sh`'s `HOT` list.
* If a shader changed, run `scripts/build_shaders.sh` before `scripts/test_crt.sh`.
* To look at what a game draws, capture frames with `scripts/headless.py ROM --capture FRAME PATH`
  (repeatable, PPM), which plays the game's input sequence as the tests do, and combine them with
  ImageMagick's `montage`.


## Coding guidelines

* Robustness first: hiding a frame, skipping devices or caching must not alter observable behavior.
  Keep things simple unless the gain is major, and measure before optimizing.
* Where code goes: `src/base/` knows nothing of the NES or a platform, and `src/emu/` is the
  console. `src/platform/common/` is shared by all targets, `pc/` by the PC programs, `mcu/` by the
  microcontrollers' firmware: what needs the chip goes in `pico/`, or behind a small `#ifdef`
  (`mcu/chip.hpp` has the inline primitives). They group their code by aspect: `audio/`, `video/`,
  `input/` and `storage/`.
* In `src/emu/`, `a_b.hpp` is what `a` offers `b` alone (`ppu_mapper.hpp`, `frontend_emu.hpp`: what
  each frontend implements for the console), and `a.hpp` is for anyone.
* Shared code tests features, not platforms: `MITE_MCU` in `src/base/` and `src/emu/`, and in
  `src/ui/` what the frontend has: `mite::features`, set by each platform's folder as
  `MITE_FEATURE_*` macros, each 0 or 1.
* Match your surroundings and keep comments minimal. Comments give reasons, not measurements, and
  don't point to docs.
* Be mindful of RAM usage. The stack is only 3 KiB on core 0, and 512 bytes on core 1.
* Prefer local lambdas over single-use helper functions.
* Save states are taken between frames and should stay small (MCU target): don't serialize state
  that can be inferred there. When the serialized state changes, bump `SAVE_STATE_VERSION`
  (`src/emu/emu.cpp`), or the mapper's `STATE_VERSION` if only its games' state changed.
* `int32_t` is `long` on ARM, so e.g. `std::clamp(int32_t, int, int)` doesn't compile there.
* Code lives in `namespace mite`: names found from outside (TinyUSB callbacks, symbols read by
  `device.py`) need `extern "C" MITE_EXPORT` to keep their plain names and survive the firmware's
  `-fwhole-program` link: without either, TinyUSB silently falls back to its default callback.
* Magic tags are four ASCII bytes in memory order (a little-endian `u32`), starting with `NM`.


### Hot code

* It must compile to good code on both cores without fiddly tricks that lean on compiler quirks
  (e.g. an `asm` barrier plus `#pragma GCC unroll` in a generic helper). Intrinsics and assembly are
  fine in helpers (`src/base/mem.hpp`). Try the simplest form first, and check the generated code on
  both cores. GCC's register allocation in tight loops is fragile, so recount the instructions in a
  loop after touching it. Don't trade RAM for speed lightly.
* Only functions declared inline (member functions defined in a class included) or called once are
  inlined: the first within GCC's size limits, the second unless the caller grows too much, so any
  edit can tip them. Hot code leaves no such choice to GCC: decide by intent, marking what it
  inlines or calls `MITE_ALWAYS_INLINE` or `MITE_NEVER_INLINE` (only the latter works for a function
  defined in another `.cpp`). Trivial functions need no mark: inlining them doesn't grow the code,
  so GCC always does. `test_hot_layout.sh` checks this. Off hot paths, mark member functions defined
  in a class with several callers `MITE_NEVER_INLINE`.
* `MITE_ALWAYS_INLINE` helpers in a `.cpp` are `static` (or in an anonymous namespace), like any
  file-local function, and not `static` in a header. A fragment of a `.cpp`'s code, which compiles
  only where that file includes it, is a `.inc` and follows the `.cpp`'s rules.
* Hot paths' data is placed by the source, or any edit can slow every game: tag it `MITE_HOT_*`
  (`base/common.hpp` says which, `docs/llm/performance.md` why), with `MITE_HOT_RODATA_ALONE` for
  tables read per tile, sample or channel event. Tags don't work on inline variables or class
  members: the section is silently dropped. In hot structs, small fields come first and arrays last.
  A mapper's state and cold data need none of this.
* On the RP2350, the code sits alone in SRAM0-3 and everything else in SRAM4-7: keep it that way.
  Only data touched a few times per frame may go with the code (`MITE_COLD_BSS`).
* Mark setup, reset and save-state code `MITE_COLD` (optimized for size, never inlined). Its callers
  may then turn cold too (see `base/common.hpp`): after adding marks, diff the firmware's function
  sizes (`nm -C -S`) with the previous build's, where only the marked functions and their callees
  should change.
* Mark every interrupt handler `MITE_IRQ_ON_CORE0` or `MITE_IRQ_ON_CORE1`. The build then checks
  that it never calls flash, which flash writes make unreadable.


## Benchmarks

* Release builds only. Benchmarking on PC isn't relevant in practice. For boards, see the
  "Measuring" section in `docs/llm/device.md`.
* A/B against another commit: `scripts/build_reference.sh [commit] [name]` builds it and prints the
  build's folder.
* On a board, `MITE_PROFILE_BEGIN` / `MITE_PROFILE_END` (`src/emu/profile.hpp`) measure code
  regions. Speed varies with where code sits within 16-byte blocks: to judge a micro-optimization in
  a function, add `MITE_PROFILE_SHIFT(n)` at its top and average runs with n = 0 and 8
  (`docs/llm/device.md` has the caveats).


## Inspecting generated code

`scripts/show_asm.py --build <name> <file>` prints the assembly of a file, compiled with that
build's flags: any build for the core, e.g. `pico2_hdmi` for the M33, `pico2_riscv_hdmi` for Hazard3
and `pico_hdmi` for the M0+. To see exactly what runs on the board, after LTO, disassemble a
function of the firmware with source lines (by its exact `nm -C` name):

```sh
~/.pico-sdk/toolchain/15_2_Rel1/bin/arm-none-eabi-objdump -d -C -l --no-show-raw-insn --disassemble='mite::cpu_steps()' ../mite_build_pico2_hdmi/mite_pico.elf
```
