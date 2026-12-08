# Boards

Which boards run NESmite, how to build the firmware for one, and which GPIOs it uses. For players,
the pages in `setup/` explain how to set up each board. To run and measure the firmware from the PC,
see [device.md](device.md).


## Supported boards

| Board | Chip, flash | Built in | Status |
| --- | --- | --- | --- |
| Waveshare RP2040-PiZero | RP2040, 16 MiB | HDMI, SD slot | Tested (the main test board) |
| Waveshare RP2350-PiZero | RP2350B, 16 MiB | HDMI, SD slot | Tested, on its ARM and RISC-V cores |
| Raspberry Pi Pico | RP2040, 2 MiB | | Tested with composite video |
| Adafruit Metro RP2350 | RP2350B, 16 MiB | SD slot | Tested with HDMI through Adafruit's DVI adapter |
| Adafruit Feather RP2350 | RP2350A, 8 MiB | | Tested with HDMI through Adafruit's DVI adapter |
| Raspberry Pi Pico 2 W | RP2350A, 4 MiB | Bluetooth | Tested occasionally, outside the regular runs |
| Raspberry Pi Pico W | RP2040, 2 MiB | Bluetooth | Tested occasionally, outside the regular runs |
| Raspberry Pi Pico 2 | RP2350A, 4 MiB | | Untested |
| Adafruit Feather RP2040 | RP2040, 8 MiB | | Untested |
| Adafruit Metro RP2040 | RP2040, 16 MiB | SD slot | Untested |
| Adafruit Feather RP2040 DVI | RP2040, 8 MiB | HDMI | Untested |
| Adafruit Fruit Jam | RP2350B, 16 MiB | HDMI, SD slot, USB-A ports, headphone jack, PSRAM | Untested |
| Waveshare RP2350-Tiny | RP2350A, 4 MiB | | Tested occasionally, outside the regular runs |
| [PicoNES PCBs](https://github.com/PicoPlus-devel/pico_shared/tree/main/PCB) | By the board they carry | HDMI, SD slot | Untested |

* **The Raspberry Pi Pico boards** (Pico, Pico W, Pico 2, Pico 2 W) are wired alike. The Pico
  firmware also runs on a Pico W, and the Pico 2 firmware on a Pico 2 W, because the wireless chip
  uses none of the firmware's GPIOs. `pico_w` and `pico2_w` builds support Bluetooth gamepads
  ([peripherals.md](peripherals.md#bluetooth-gamepads)). On the Pico W, Bluetooth leaves no RAM for
  PIO-USB.
* **The PicoNES PCBs** come in three kinds. v2.x carries a Raspberry Pi Pico or Pico 2 and uses its
  firmware. Mini carries a Waveshare RP2040-Zero or RP2350-Zero. Micro carries a Waveshare
  RP2350-USB-A and takes USB gamepads only.
* **Flash size** limits the games: a ROM runs from a cache in flash
  ([storage.md](storage.md#rom-cache)), which on a Pico can't hold the largest ROMs.
* **PSRAM** lifts that limit: the firmware finds the chip at startup and runs ROMs from it
  ([storage.md](storage.md#psram)). The Fruit Jam has 8 MiB built in. The Waveshare RP2350-PiZero,
  Feather RP2350 and Metro RP2350 may have one.
* **Composite video needs an accurate clock**, so boards with a ceramic resonator instead of a
  crystal aren't supported ([composite_output.md](composite_output.md#design-decisions)).


## Building for a board

The firmware needs CMake, Ninja, Python 3, and the Pico SDK with its toolchains, at the versions in
`src/platform/pico/sdk.cmake`. The build looks for them where the Pico VS Code extension installs
them (`.pico-sdk` in the user's folder): it downloads an SDK version, its toolchains, CMake and
Ninja when it creates or imports a project that uses that version. To use other folders, pass
`-DPICO_SDK_PATH` and `-DPICO_TOOLCHAIN_PATH`. On Linux and macOS, the SDK's picotool needs libusb
1.0 for the RP2350.

Each build is for one board and one set of outputs, and is named after them: the board file in
`src/platform/pico/boards/`, then a word for each option, in this order:

```text
<board>[_riscv]_(hdmi|composite|lcd)[_piousb]
```

| Word | Means |
| --- | --- |
| `riscv` | Builds for an RP2350's RISC-V cores instead of its ARM ones |
| `hdmi`, `composite`, `lcd` | The video output ([hdmi_output.md](hdmi_output.md), [composite_output.md](composite_output.md), [lcd_output.md](lcd_output.md)) |
| `piousb` | Reads the USB gamepads on the board's PIO-USB port ([peripherals.md](peripherals.md#pio-usb-port)) |

So `pico2_composite` is a Pico 2 (or Pico 2 W) with composite video. The audio output isn't part of
the name: the settings pick it among those the build offers
([audio_output.md](audio_output.md#i2s-and-pwm)), and CMake options describe the LCD module
([lcd_output.md](lcd_output.md#modules)). The scripts, the build folders and the release files go by
these names: `scripts/build.sh NAME` builds one in `../mite_build_NAME/`. By hand:

```sh
cmake -S . -B ../mite_build_pico2_composite -G Ninja -DMITE_BUILD=pico2_composite
cmake --build ../mite_build_pico2_composite --target mite_uf2
```

The `mite_uf2` target makes a `mite.uf2` file to copy to the board
([firmware.md](firmware.md#standalone-start)). On Windows, run the commands in PowerShell, each on
one line, after putting the extension's CMake and Ninja on the PATH (with the versions in your
`.pico-sdk` folder):

```powershell
$env:Path = "$HOME\.pico-sdk\cmake\v4.3.4\bin;$HOME\.pico-sdk\ninja\v1.13.2;$env:Path"
```

Not every combination works:

* RISC-V needs an RP2350.
* Composite video, the LCD and PIO-USB need pins in the board file: the PicoNES boards have none for
  composite, only the Raspberry Pi Pico boards have them for the LCD, and the Feathers have none for
  PIO-USB.
* On the Feathers, HDMI builds play sound over HDMI only.

By default, `scripts/build.sh` builds the PC's builds and a few firmware ones that together cover
every output and core.

### Releases

`scripts/release.sh` builds a release's UF2 files into `../mite_release/<version>/`, one for each
board's usual setup, named as the setup pages give them. The version is the one in `CMakeLists.txt`.

### Your own board

Start from a copy of the closest file in `src/platform/pico/boards/`.
`src/platform/pico/board.cmake` lists what a board file sets: the Pico SDK board, which gives the
chip and the flash; the GPIOs of each function the board has; and, optionally, the default video
output. Instead of a name, the build then takes the options that a name sets:

| Option | Values |
| --- | --- |
| `MITE_BOARD` | The name of a file in `src/platform/pico/boards/`, or the path of your own board file |
| `MITE_VIDEO_OUTPUT` | `hdmi`, `composite` or `lcd`, or none for the default of the board file |
| `MITE_PIO_USB` | `ON` reads the USB gamepads on the board's PIO-USB port |
| `PICO_PLATFORM` | `rp2350-riscv` builds for an RP2350's RISC-V cores |

```sh
cmake -S . -B ../mite_build_my_board -G Ninja -DMITE_BOARD=path/to/my_board.cmake \
    -DMITE_VIDEO_OUTPUT=hdmi
cmake --build ../mite_build_my_board --target mite_uf2
```

For a board the SDK doesn't know, `pico` (RP2040) or `pico2` (RP2350A) usually works as the SDK
board, because the firmware asks the flash chip for its size. An RP2350B, an unusual flash chip, or
pins that the SDK's header assigns to something else need an SDK board header. Put it in an `sdk/`
folder next to the board file, named after the board.

### pico-bootLoader

[pico-bootLoader](https://github.com/PicoPlus-devel/pico-bootLoader) starts a program picked from an
RP2350 board's SD card, and keeps the first 512 KiB of flash. The CMake option
`MITE_PICO_BOOTLOADER` (ARM cores only) moves NESmite's flash layout past them.

pico-bootLoader numbers the boards it supports (`HW_CONFIG`), and its programs share their wiring
(`pico_shared/BoardConfigs.cmake`), which differs from NESmite's. The `picoplus_` board files follow
it, and drive no GPIO that it leaves unused, so that NESmite runs on boards built for it.

`scripts/build_for_pico_bootloader.sh` builds them into `../mite_pico_bootloader/emu/`, as on the
card: one `<HW_CONFIG>/picoNESmite.uf2` per board. The card also needs the line
`picoNESmite;nes;Nintendo Entertainment System (NESmite)` in `/emu/emulators.txt`, and in
`/emu/console.txt` on a card with categories.


## Pins

The board files give each function's GPIOs, and the setup pages show the pins that the releases use.
In the tables below, the parentheses give the header pin's number or label. The NES controller
port's lines go by their names: CLK (clock), OUT (latch) and D0 (data) for a gamepad, D3 (light
sensor) and D4 (trigger) for the light gun.

### Waveshare PiZero boards

The Waveshare RP2040-PiZero and RP2350-PiZero have the same GPIOs on their 40-pin headers, in a
different order from a Raspberry Pi's, and are wired alike. The schematics are on Waveshare's wiki
([RP2040-PiZero](https://www.waveshare.com/wiki/RP2040-PiZero),
[RP2350-PiZero](https://www.waveshare.com/wiki/RP2350-PiZero)).

| Function | GPIO (header pin) |
| --- | --- |
| NES gamepad 1 | GP5 CLK (10), GP9 OUT (32), GP4 D0 (8) |
| NES gamepad 2 | GP10 CLK (23), GP11 OUT (19), GP12 D0 (21) |
| Light gun | GP13 D3 (33), GP15 D4 (29) |
| Composite | GP22-26 (15, 16, 18, 22, 37) |
| I2S | GP8 data (24), GP0 bit clock (27), GP1 word select (28) |
| PWM audio | GP0 left (27), GP1 right (28) |

The NES gamepads use the same GPIOs as in pico-infonesPlus, except gamepad 1's D0, which it puts on
GP6, a PIO-USB GPIO on the RP2040-PiZero.

The boards' own ports take other GPIOs, some of which are also on the header:

| Port | RP2040-PiZero | RP2350-PiZero |
| --- | --- | --- |
| HDMI video | GP22-29 | GP32-39 |
| HDMI DDC and CEC | GP2, GP3, GP16 | GP44-46 |
| SD card | GP18-21 | GP30-31, GP40-43 |
| PIO-USB | GP6, GP7 | GP28, GP29 |

So on the RP2040-PiZero, composite video shares GPIOs with HDMI: leave its HDMI port empty.

### Waveshare RP2350-Tiny

Only the pads on its edges are used, so HDMI comes from the PIO: the HSTX GPIOs include back pads.
GP27-29 reach their pads through 47 Ω resistors, which rule out composite video there. The schematic
is on [Waveshare's wiki](https://www.waveshare.com/wiki/RP2350-Tiny).

USB gamepads get no power when the board is powered from its 5V pad: a diode on its USB-C adapter
(S4) blocks it.

| Function | GPIO |
| --- | --- |
| HDMI | GP0-1 D2, GP2-3 D1, GP4-5 D0, GP6-7 clock |
| Composite | GP0-4 |
| SD card | GP26 clock, GP27 MOSI, GP28 MISO, GP29 CS |
| NES gamepads | GP13 CLK, GP12 OUT, GP11 D0 of gamepad 1, GP10 D0 of gamepad 2 |
| Light gun | GP9 D3, GP10 D4 (D0 of gamepad 2) |
| I2S | GP8 data, GP14 bit clock, GP15 word select |
| PWM audio | GP14 left, GP15 right |

### Raspberry Pi Pico boards

The Raspberry Pi Pico, Pico W, Pico 2 and Pico 2 W are wired alike. HDMI is on the Pico DVI Sock's
GPIOs, which on a Pico 2 are the HSTX ones.

| Function | GPIO (pin) |
| --- | --- |
| SD card | GP2 clock (4), GP3 MOSI (5), GP4 MISO (6), GP5 CS (7) |
| NES gamepad 1 | GP6 CLK (9), GP8 OUT (11), GP7 D0 (10) |
| NES gamepad 2 | GP9 CLK (12), GP11 OUT (15), GP10 D0 (14) |
| Light gun | GP27 D3 (32), GP28 D4 (34) |
| HDMI | GP12-13 D0 (16, 17), GP18-19 D1 (24, 25), GP16-17 D2 (21, 22), GP14-15 clock (19, 20) |
| Composite | GP16-20 (21, 22, 24, 25, 26) |
| LCD | GP14 SCK (19), GP15 SDI (20), GP12 SDO (16), GP13 CS (17), GP16 DC (21), GP17 reset (22) |
| I2S | GP26 data (31), GP0 bit clock (1), GP1 word select (2) |
| PWM audio | GP0 left (1), GP1 right (2) |
| PIO-USB | GP21 D+ (27), GP22 D- (29) |
| Light gun test LED (composite builds) | GP15 (20) |

An LCD module may lack SDO, and either CS or reset: those pins then stay unconnected
([lcd_output.md](lcd_output.md#modules)).

### Adafruit boards

Each family shares a layout, so a circuit built for one board fits the others, even though the GPIOs
behind the pins differ. The NES controller port's lines sit next to each other in the port's order
(CLK, OUT, D0), related functions take neighboring pins, and SDA and SCL stay free for I2C devices,
such as controllers that plug into the STEMMA QT connector. The light gun's D4 shares gamepad 2's
D0. Each board file explains its choices.

Composite video avoids the GPIOs that drive an LED, which would distort the signal.

#### Feathers

The NES controller port's lines run down the right edge, and the SD card, composite video and audio
are on the left edge. HDMI builds play sound over HDMI only, and the Feathers have too few pins for
PIO-USB.

| Function | Feather RP2040 | Feather RP2040 DVI | Feather RP2350 |
| --- | --- | --- | --- |
| NES gamepads' CLK | GP13 (D13) | GP13 (D13) | GP7 (D13) |
| NES gamepads' OUT | GP12 (D12) | GP12 (D12) | GP4 (D12) |
| NES gamepad 1's D0 | GP9 (D9) | GP9 (D9) | GP9 (D9) |
| NES gamepad 2's D0, light gun D4 | GP8 (D6) | GP6 (D6) | GP6 (D6) |
| Light gun D3 | GP7 (D5) | GP5 (D5) | GP5 (D5) |
| SD card clock, MOSI, MISO, CS | GP18-20, GP24 (SCK, MOSI, MISO, D24) | GP14, GP15, GP8, GP24 (SCK, MOSI, MISO, D24) | GP22, GP23, GP20, GP24 (SCK, MOSI, MISO, D24) |
| Composite | GP25-29 (D25, A0-A3) | GP25-29 (D25, A0-A3) | GP25-29 (D25, A0-A3) |
| I2S bit clock, PWM left | GP0 (TX) | GP0 (TX) | GP0 (TX) |
| I2S word select, PWM right | GP1 (RX) | GP1 (RX) | GP1 (RX) |
| I2S data | GP11 (D11) | GP11 (D11) | GP11 (D11) |
| HDMI | Breakout: GP26-27 D0 (A0, A1), GP28-29 D1 (A2, A3), GP0-1 D2 (TX, RX), GP10-11 clock (D10, D11) | Built in: GP16-23, DDC on GP2-3 (SDA, SCL) | DVI adapter: GP12-19, DDC on GP2-3 (SDA, SCL), CEC on GP10 (D10), hot-plug detect on GP11 (D11) |

#### Metros

The NES controller port's lines are on A0-A3 and the light gun's D3 on D10, then audio on the next
three pins, which on the Metro RP2350 are D11, D22 and D23. Audio also works with HDMI.

| Function | Metro RP2040 | Metro RP2350 |
| --- | --- | --- |
| NES gamepads' CLK | GP26 (A0) | GP41 (A0) |
| NES gamepads' OUT | GP27 (A1) | GP42 (A1) |
| NES gamepad 1's D0 | GP28 (A2) | GP43 (A2) |
| NES gamepad 2's D0, light gun D4 | GP29 (A3) | GP44 (A3) |
| Light gun D3 | GP10 (D10) | GP10 (D10) |
| I2S data | GP11 (D11) | GP11 (D11) |
| I2S bit clock, PWM left | GP12 (D12) | GP22 (D22) |
| I2S word select, PWM right | GP13 (D13) | GP23 (D23) |
| Composite | GP2-6 (D2-D6) | GP2-6 (D2-D6) |
| HDMI | Breakout: GP4-5 D0 (D4, D5), GP6-7 D1 (D6, D7), GP8-9 D2 (D8, D9), GP2-3 clock (D2, D3) | DVI adapter: GP12-19, DDC on GP20-21 (SDA, SCL), GP26-27 off the header |
| SD card | Built in: GP18 clock, GP19 MOSI, GP20 MISO, GP23 CS | Built in: GP34 clock, GP35 MOSI, GP36 MISO, GP39 CS |
| PIO-USB | GP24 D+ (D24), GP25 D- (D25) | USB Host pins: GP32 D+, GP33 D-, GP29 turns on their 5 V |

#### Fruit Jam

Its header has a layout of its own, as D8 and D9 also go to the Wi-Fi chip. The headphone jack and
speaker are its I2S output, on a TLV320DAC3100 codec
([audio_output.md](audio_output.md#the-tlv320dac3100-codec)).

| Function | GPIO (label) |
| --- | --- |
| NES gamepads | GP9 CLK (D9), GP10 OUT (D10), GP6 gamepad 1's D0 (D6), GP7 gamepad 2's D0 (D7) |
| Light gun | GP8 D3 (D8), GP7 D4 (gamepad 2's D0) |
| Composite | GP41-45 (A1-A5) |
| HDMI | Built in: GP12-19, DDC on GP20-21 |
| SD card | Built in: GP34 clock, GP35 MOSI, GP36 MISO, GP39 CS |
| PIO-USB | Built in, to the USB-A ports' hub: GP1 D+, GP2 D-, GP11 turns on their 5 V |
| I2S | Built in, to the codec: GP24 data, GP26 bit clock, GP27 word select, GP20-21 I2C, GP22 reset |


## Wiring

The setup pages cover the wiring. A few points apply to other boards and setups:

* **Adafruit's DVI adapter** works only if its flat cable goes in the right way round at both ends,
  as
  [Adafruit shows](https://learn.adafruit.com/using-dvi-video-in-circuitpython/adafruit-hardware).
  Otherwise the display gets no signal.
* **The Pico DVI Sock** works with the Raspberry Pi Pico firmware, sound included. It leaves DDC,
  CEC, hot-plug detect and +5 V unconnected. The firmware needs none of them, but most displays show
  nothing until the +5 V pad gets power (3.3 V is likely enough).
* **The light gun's lines** need no resistors: the gun only pulls them low, and the firmware pulls
  them up. Where its D4 shares gamepad 2's D0, unplug that gamepad when using the light gun.
* **A USB socket for PIO-USB** has its D+ and D- wired to the PIO-USB GPIOs. A USB-C socket also
  needs a 56 kΩ resistor from each CC pin to 5 V, or USB-C hubs won't connect.
  [peripherals.md](peripherals.md#pio-usb-port) says what the port needs on each board.
