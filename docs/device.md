# Running on the boards

`scripts/device.py` runs the firmware on a board from the PC, through a debug probe: to measure its
speed, to play, or to install it. For the boards, their builds and their wiring, see
[boards.md](boards.md). For how the firmware works inside, see [firmware.md](firmware.md).


## Setup

`device.py` looks for the Pico SDK, its toolchains and openocd where the Pico VS Code extension
installs them (`~/.pico-sdk`). Build the firmware (`scripts/build.sh NAME`, see
[boards.md](boards.md#building-for-a-board)), and for `--verify` the `release` build too.

The debug probe is a Raspberry Pi Pico running the
[debugprobe](https://github.com/raspberrypi/debugprobe/releases) firmware
(`debugprobe_on_pico.uf2`), wired to the board's SWD pins. For the PiZero boards:

| Probe (Pico)  | PiZero                   |
| ------------- | ------------------------ |
| GP2           | H1 SWCLK                 |
| GP3           | H1 SWDIO                 |
| GND           | H1 GND                   |
| VBUS (pin 40) | 40-pin header pin 2 (5V) |

On a Pico, SWCLK, SWDIO and GND go to its three debug pads, and the 5 V to its VBUS pin (pin 40).

The probe powers the board. Don't also power a PiZero through its USB-C ports, because their 5 V is
tied to the header's. The probe's 5 V also powers a gamepad plugged into either USB-C port through a
USB-C OTG adapter. A powered USB hub for the probes is a good idea.

### Several probes

With one probe attached, `device.py` uses it for any board, on Tcl port 6666. With several, either
`--probe SERIAL` picks one, or `private/env/debug_probes.json` (ignored by git) gives each board its
own probe, so that boards can run at the same time:

```json
{
    "pico2": {"serial": "E6604430XXXXXXXX", "tcl_port": 6666},
    "pico2_riscv": {"serial": "E6604430YYYYYYYY", "tcl_port": 6667}
}
```

Each key is a build's `PICO_BOARD`. To keep a second board of a kind for the RISC-V builds, add
`_riscv` to its key: the RISC-V builds then pick it over the plain key's. Then switching between ARM
and RISC-V builds doesn't rewrite a board's firmware each time. Once the file exists, `device.py`
refuses a board that the file doesn't list, rather than guess its probe.

`lsusb -v -d 2e8a:000c | grep iSerial` lists the attached probes' serials. Only one `device.py` can
use a probe at a time: a second one fails with "probe busy".

### Only the reset wired

A board whose SWD pins can't be wired yet (the Feathers need a JST-SH cable for them) can still be
flashed without pressing its buttons. Wire the probe's reset output (GP1) to the RUN pin (RST on the
Feathers), and connect the grounds. Configure the build with `-DMITE_BOOTSEL_VIA_DOUBLE_RESET=ON`:
its loader then enters BOOTSEL mode after two resets in a row, which adds a pause at every start.
Copy that build's `mite.uf2` to the board once by hand. From then on, `scripts/usb_flash.py BUILD`
builds the firmware, resets the board twice and loads the firmware with picotool. It picks the probe
as `device.py` does.


## Usage

`scripts/device.py run --help` lists the options. For example:

```sh
scripts/device.py run pico_hdmi path/to/game.nes --frames 1200 \
    --input "200 T10 90 T10 90 R500"
```

prints the cycles per frame, their share of the NTSC frame time, and how often ROM reads hit the
flash's cache:

```
rp2040, 252 MHz, XIP EBh quad /2 rxdelay 1
1200 frames: 1,763,623 cycles/frame (min 1,291,593, max 2,333,573), 42.1% of the NTSC frame time, 142.9 fps
XIP cache: 33,007 accesses/frame, 40 misses/frame, 99.88% hits
```

| Command | What it does |
| --- | --- |
| `run` | Runs a ROM for some frames and reports. Flat out with nothing on screen, unless `--live` or `--speed` |
| `play` | Plays on the output with the USB and NES gamepads, until Ctrl+C ([peripherals.md](peripherals.md)) |
| `install` | Installs the firmware in flash, so that the board starts in Home at power-up, without the PC |
| `roms` | Lists the ROMs stored in flash, by CRC |
| `light_gun_test` | Measures the light gun's light sensor against an LED in front of it ([peripherals.md](peripherals.md#measurements)) |

The build comes first: its name, or a custom build's folder (with a slash). `device.py` reads the
board and the video output from the build's folder. Without a ROM, `run` and `play` show Home
([ui.md](ui.md)), and the quick menu's Quit returns there. A `run` started with a ROM ends at Quit
instead.

What `--help` doesn't say:

* **The input.** Without `--input`, `run` plays the game's input from the test plan, or else the
  default one, as `scripts/headless.py` does ([testing.md](testing.md)). So a run long enough to get
  past the title screen measures gameplay. `--input ""` plays none.
* **The SD card.** `play` uses it for settings and saves, and the command line's options override
  the settings for the run. `run` leaves the card alone unless given `--sd`, so that measurements
  don't depend on it. Without a card, saving is disabled.
* **`--720p`** sends HDMI at 1280x720, on the boards with HDMI from the HSTX, at its clock and
  voltage. The resolution saved on the SD card doesn't apply to `device.py` runs.
* **`--live`** paces the run to the video output. The timing leaves out the waiting, so it still
  shows the emulation's cost. The signal only lasts while `device.py` runs: if the monitor shows
  nothing, check its input source.
* **`--verify`** compares the output and the final state with `mite_headless`'s. It checks once per
  second of game time for the first 32 seconds, then at the end, to narrow down when a difference
  began. Hashing makes a run up to 3 times slower, so measure speed without it. It doesn't work with
  `--sd` or with speeds above 1x. With `--live`, the audio isn't compared, because its rate follows
  the output.
* **`.fds` files** run as on the PC. `device.py` writes the best known BIOS found in the game's
  folder to flash, if it isn't there already.
* **`--from-state` and `--to-state`** exchange save states with the PC's programs
  ([storage.md](storage.md#files)).
* **Flash.** `run` and `play` write their build to flash as `install` does, so the board starts the
  last build at power-up. Until then, they leave the board stopped. They refuse to overwrite flash
  that holds something else, such as a new board's demo program: `install --overwrite` overwrites it
  once. Without a probe, `mite.uf2` installs the same firmware
  ([firmware.md](firmware.md#standalone-start)).

A firmware that stops on an error while standalone freezes the picture until power is cycled.


## Measuring

Runs are deterministic: for one binary, cycle counts repeat within a few cycles. Don't rebuild a
firmware while a background run uses it.

* **Measure in gameplay**, not on a title screen, and report the average and the worst frame.
* **Run the boards together.** With a probe each, they don't affect each other's numbers. For
  example, with a board per core:

  ```sh
  for build in pico_hdmi pico2_hdmi pico2_riscv_hdmi; do
      scripts/device.py run "$build" "$ROM" --frames 600 &
  done
  wait
  ```

* **Report every core**, and for fast-forward changes at 4x too (`--speed 4 --frames 1800` takes
  about 10 s).
* **Code placement** moves the totals by up to 0.5% with identical instructions, because speed
  depends on where code falls within the chip's 16-byte fetch blocks. To judge a small change to a
  function, add `MITE_PROFILE_SHIFT(n)` at its top and average runs with n = 0 and 8. On ARM, an
  early constant pool may absorb shifts that aren't a multiple of 4. A shift of 8 keeps each
  instruction at its place within its 4-byte word, so it can't average out the RISC-V fetch
  alignment: there, measure each part of a change as a separate build.
* **Fast-forward output can't be hashed.** Save a 1x and a 4x run with `--to-state` and `cmp` the
  files, on every core.
* **A cleanup that shouldn't change the firmware:** compare the `objcopy -O binary` images.

### Code regions

`MITE_PROFILE_BEGIN(n)` and `MITE_PROFILE_END(n)` (`src/emu/profile.hpp`) count the cycles spent
between them and how often that code runs. `run` prints each region:

```
Region 0: 1,949 cycles/call, 235.0 calls/frame, 16.7% of frame
```

Place them for one investigation, and remove them before committing. The markers can change the code
around them and inflate the frame. So for tight loops, and for a final verdict, compare the totals
of builds without them. A region around a `frontend_*` callback also counts the firmware's work
there. The RP2040 has no cycle counter, so it uses SysTick, and a region must take under 2^24
cycles. To add regions, raise `PROFILE_REGIONS`.

### Sampling

For an overview of a whole frame without touching the firmware, `run --sample` (or `play --sample`)
reads the PC of core 0 between polls and prints the functions it was found in, by share. The M33
reports it while running, and the other cores are halted for each sample, which their cycle counts
leave out.
