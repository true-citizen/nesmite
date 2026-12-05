# Firmware internals

How the firmware splits its work between the chip's two cores, uses its RAM and flash, starts up,
and talks to the PC. The code is in `src/platform/pico/`, plus `src/platform/mcu/`, which is shared
by all microcontrollers. To run it, see [device.md](device.md).

The code defines the layouts: `image.hpp` for the flash, `control.hpp` for the PC's mailbox, and
`ld/` for the RAM. `device.py` mirrors the first two.


## Two cores, one frame buffer

Core 0 emulates. Core 1 owns the video output ([hdmi_output.md](hdmi_output.md),
[composite_output.md](composite_output.md), [lcd_output.md](lcd_output.md)) and feeds the audio
output ([audio_output.md](audio_output.md)).

The cores share a single frame buffer (`screen`, in `src/platform/mcu/video/output.cpp`), which core
1 shows as it is. Core 1 encodes each line just before sending it, and core 0 writes the lines ahead
of that:

* **At normal speed**, core 0 writes at most 8 lines ahead of the output, for the least latency.
  This also paces the emulator to the display. A line that isn't written in time shows the previous
  frame's line, and the signal never stops: `device.py` counts them. Between two pictures, core 0
  writes no lines and may get about 24 lines ahead. So when the game latches the controllers, core 0
  first waits until the output is within 8 lines. A light gun's reads wait until it's closer still
  ([peripherals.md](peripherals.md#light-gun)).
* **Overclocking** adds lines between the pictures of two frames
  ([architecture.md](architecture.md#overclocking)). If a frame's first line misses the next output
  frame, the frame waits for the one after, which halves the game's speed. With 8 lines of lead, the
  extra lines would have to fit in about an eighth of a frame. So once a frame's first line is
  written, core 0 may run further ahead: the more extra lines there are, the further. The sound's
  delay grows by the same amount, and the latch doesn't wait. Dendy games, which also add lines,
  work the same way.
* **Fast-forwarding**, core 0 may write a line as soon as the output has shown it in the previous
  frame, so a frame drawn faster than it's shown doesn't tear. At half speed, a frame is spread over
  two output frames ([fast_forward.md](fast_forward.md)).
* **When emulation stops**, the last frame stays on screen. A UI should draw over it or into it, as
  the menus and Home do ([ui.md](ui.md#design)), rather than add a buffer of its own.

The buffer holds a whole frame, so it's kept small:

* **Pixels** are palette indices (0-31), packed into 5 bits each (`Scanline` in
  `emu/frontend_emu.hpp`). That saves 22.5 KiB over a byte per pixel. The PPU packs them as it hands
  a line over, which costs core 0 under 1%.
* **Colors** (the 32 palette entries and the emphasis, `ScanlineColors`) are stored only when they
  change, in a table of 32 sets per frame, rather than with each line. That saves about 6 KiB.
  Tested games need at most 18 sets (Indiana Jones and the Last Crusade's title screen). Frames
  alternate between two tables, because the screen shows parts of two frames at once.

  A frame that needs more than 32 sets reuses the last set, after waiting until the output has shown
  the frame's lines so far. The wait slows fast-forward down. If those lines are shown again, as at
  half speed, they have the wrong colors.


## RAM

The firmware runs from RAM. Two things can slow a core down there: its code and data competing for
the same memory bank, and anything else reading that bank (the other core, the DMA). So on both
chips, the firmware puts them in separate banks.

**RP2350.** Code sits alone in SRAM0-3 and everything else in SRAM4-7, so that loads and stores
don't stall instruction fetches. That's about 3% faster, and the timing depends less on the data's
layout. Data touched only a few times per frame goes with the code (`.cold_bss`). Core 0's stack is
at the top of SRAM4-7. Core 1 and the constants that the DMA reads get SRAM8-9, linked as one region
(scratch X).

**RP2040.** Code and data share one bus, so they can't compete with each other, only with other bus
masters. The firmware uses the four 64 KiB banks unstriped (addressed from `0x21000000`), so that
each bank serves one master:

| Bank | Holds |
| --- | --- |
| SRAM0 | The frame buffer and the other video output buffers (`.bss.output`). Core 0 only writes scanlines there. Also the `device.py` mailbox (`device_control`) and, on the Pico W, part of the Bluetooth stack's data (`ld/sdk_overrides/rp2040/`), which have no room in core 0's banks and are touched rarely. Zeroed by `main.cpp`, as it lies outside the SDK's `.bss` |
| SRAM1-3 | Core 0's code and data, with its stack on top |
| SRAM4-5 | Scratch X: core 1's code and stack, and the DMA data |

Striped banks, the default, spread every master's accesses over all banks, and made core 0 about 2%
slower.

The firmware has no heap and links no allocator. The mapper object is built in a static buffer. Logs
go straight to the SDK stdio, because newlib's buffered stdio would bring `malloc` back. The stacks
are small: 3 KiB for core 0, and 512 bytes for core 1. Core 0 needs the most when a Bluetooth event
arrives while the game reads the controllers, deep in the emulator.

To free RAM on the RP2040 during development, lower `MITE_CART_RAM_KIB`
(`cmake/mite_options.cmake`). Carts that need more cart RAM then don't load. PIO-USB
([peripherals.md](peripherals.md#pio-usb-port)) takes about 9 KiB more, for its code and its
endpoints.


## Flash

From its start, the flash holds the loader, the cold code ([Code in flash](#code-in-flash)), the
installed firmware, the header database (with room to grow), the FDS BIOS, and the
[ROM cache](storage.md#rom-cache) up to its end, or up to what another program keeps there
(`MITE_FLASH_RESERVED_END` in the board file). A build for pico-bootLoader starts this layout after
that program's 512 KiB ([boards.md](boards.md#pico-bootloader)).

**Wireless chip firmware.** On boards with Bluetooth, the chip firmware, which its driver loads at
startup, is linked into the 256 KiB below the SDK board flash end, or below what another program
keeps there, and the ROM cache ends below it. `device.py` and the UF2 write it after a header page
with its CRC, which the firmware checks before starting the chip (`storage/image.hpp`,
`cyw43_hci.cpp`).

**Size.** The firmware asks the flash chip for its size at startup, so a board with a larger chip
than its SDK board's can use all of it. The firmware reads the last byte of the JEDEC ID, trusts
values from 1 MiB up, and uses at most the 16 MiB that XIP reaches. Otherwise it falls back to the
build's `PICO_FLASH_SIZE_BYTES`.

**ROMs** are read in place through XIP (the chip's memory-mapped flash, with a cache). Nearly all
reads hit the cache, so copying a ROM to SRAM makes no difference.

**Read mode.** The firmware is a RAM image, without the boot stage that usually sets up the flash.
So it sets up quad reads itself, at 105 MHz and half the system clock at most. On the RP2040 it
follows the SDK's `boot2_w25q080`, and on the RP2350 `flash_select_xip_read_mode()` from the
bootrom. It does so twice:

* At startup, for the boot clock, before the static constructors run (`flash_start()`). When the
  RP2350's bootrom starts a RAM image, flash reads as zeros until then.
* Right after raising the clock (`flash_set_clock()`). Between the clock change and this step, the
  flash runs out of spec, so the code that changes the clock (`setup_clocks()` in `main.cpp`) can't
  be cold or read constants from flash.

**Quad mode** needs the quad enable bit (QE) of the flash, which turns two of its pins into data
lines. Winbond's usual chips leave the factory with it set, GigaDevice's and Puya's without, and the
RP2350 bootrom doesn't set it. So at startup (`probe_flash()`) the firmware sets it where the chip's
SFDP table (a standard self-description) says. Older tables leave that out: then it uses the place
nearly all chips use, status register 2, which some chips write along with register 1 and others
alone, so it tries both. It writes the bit only if it reads as unset, since the register wears like
flash, and clears the chip's write protection along the way. Chips without quad mode aren't
supported.

**Clock.** Nearly every chip is rated for 104 MHz in this mode, some for 133 MHz. The ID can't tell
them apart, because revisions that share an ID differ, nor can the SFDP table. The limit is 105 MHz,
1% over, so that 315 MHz divides by 3. Thanks to the XIP cache, a lower clock barely affects speed.
Calibrating the clock at startup was rejected: a marginal setting can pass, then fail once the chip
warms up.

**Erasing and writing.** Flash can't be read during an erase or a write, so `flash_erase()` and
`flash_program()` run from SRAM, as do the interrupt handlers and core 1. They also leave XIP, so
they apply the read mode again afterwards (`enter_xip()`). The SDK's calls would only restore a
slower default. Unlike the SDK functions, they don't reconnect the flash pins: on the RP2350 that
reads OTP, which stalls the APB long enough for a waiting DMA write to the PWM to starve HDMI.

**PSRAM.** Some RP2350 boards have a PSRAM chip. It shares the flash's bus, with its own chip
select, and is mapped after the flash's 16 MiB, read through the same cache. `flash_start()` resets
the chip, then measures its size: a chip ignores the address bits beyond its size, so a write just
past its end lands at its start. Without a chip, that test fails. The bootrom's flash functions
reset the chip's settings, so `enter_xip()` sets them again. Writes bypass the cache, because the
cache is emptied after a flash write, which would lose data that only the cache held. The SDK's
`hardware_psram` isn't used: it builds on the SDK's flash functions, which the firmware bypasses.

**Header database.** `run --sd`, `play` and `install` write `assets/nes20.db` unless flash already
holds it. Its CRC is in its header, which is written last, so an interrupted write leaves no valid
database. Only the ROMs on the card need it, because `device.py` looks up the headers of the ROMs it
sends. So the firmware checks the database when it mounts the SD card, and goes without it if the
check fails.


## Code in flash

The firmware keeps the code that doesn't run during play out of RAM. The RP2040 needs this: Home
wouldn't fit in its SRAM otherwise. The RP2350 has the RAM to spare but runs the same way, so that
both chips share one flash layout, at no measurable cost in play. `device.py` writes that code to
flash whenever it changed, which most new builds do.

### Cold code

Three rules decide where code runs:

* **Our code runs from RAM**, except what `MITE_COLD` marks: setup, reset, save states and error
  paths.
* **Third-party code runs from RAM**, except what the scripts in `ld/` send to flash: setup
  functions by name, and most of TinyUSB and the Bluetooth stack.
* **Interrupt handlers stay in RAM with everything they call**, since flash writes leave interrupts
  on. Each is marked `MITE_IRQ_ON_CORE0` or `MITE_IRQ_ON_CORE1`, and the build fails if one calls
  flash.

TinyUSB keeps only its interrupt code in RAM, plus `tusb_fifo.c`, which that code calls. A USB
gamepad then costs about 0.3% of a frame.

The Bluetooth stack (BTstack and the CYW43 driver) runs from flash too. What runs on every poll
stays in RAM (the SPI transfers, the run loop), and so do the small functions that each report calls
from many places, listed in `ld/sdk_bluetooth.incl`: from flash, they tripled the cost of a report.

The log formats, the C++ string literals (about 3 KiB) and the constants that only menus and setup
read (`MITE_COLD_RODATA`) are kept there too. A linker check fails the build if it doesn't find the
string literals, which catches a renamed LTO object or GCC section. The palette in use is copied to
SRAM, as core 1 reads it.

Code that runs while flash is unreadable or out of spec must do without all of this: the interrupt
handlers, core 1, and the clock change ([Flash](#flash)).

### Mappers

The mappers' code is stored in flash, in groups (`MapperFamily`) that share one 6 KiB slot in RAM.
`frontend_load_mapper_code()` copies the cart's group there, so a game keeps only the mapper code it
needs in RAM.

* **Grouping.** The linker picks a section's group by the class name within the mangled section
  name. It rejects references between groups, vtables included, so a mapper derived from
  `Mmc3Mapper<F>` must be listed in the same group as that instantiation.
* **Vtables** only get their own section with `-fdata-sections`. Over the whole program, that would
  disable section anchors and cost about 2%. So `mapper.cpp` and `basic_mapper.cpp` are built
  without LTO, and without folding identical functions (`-fno-ipa-icf`), which could put a function
  in another group.
* **RISC-V.** Its toolchain has no linker plugin to tell LTO what those two files use. So what they
  use from the rest of the program is tagged `MITE_MAPPER_API`, and an untagged symbol fails the
  link. The slot fits the largest group as the RISC-V linker measures it, before it shortens
  (relaxes) calls.
* **Expansion audio's buffer** takes the end of the slot. Games without expansion audio may run code
  there, so the APU doesn't touch the buffer unless the cart has expansion audio.
* **The build checks it.** `check_mapper_groups.py` fails the build if a function or vtable is
  outside its group, or if a group with expansion audio reaches the buffer.

### Audio code

Scratch X is tight, and only one audio output plays at a time. So the code core 1 runs for each (the
HDMI audio packets, the I2S and PWM feeds) is stored in flash like mapper code, and
`audio_output_select()` copies that of the new output into a slot there. None plays while it
switches.


## Talking to the PC

`device.py` drives the firmware through a mailbox in SRAM (`control.hpp`), over openocd's Tcl port,
and prints the firmware's log (RTT). It polls rarely, because SWD shares the bus with the CPU.
Capturing a frame stalls the firmware while the PC reads each line, and that time is left out of the
timing.

A run goes like this:

1. A rescue reset stops the cores in the bootrom, whatever ran before, even a hung RISC-V image.
2. `device.py` writes the loader and the firmware to flash where they changed. It compares only the
   firmware's header page, which holds the CRCs of the rest. If another tool changed the rest, the
   loader refuses the firmware, and `device.py` writes it again.
3. It resets the chip, and the firmware starts as at power-up
   ([Standalone start](#standalone-start)). So every run tests that path.
4. At the end, another rescue reset leaves the chip at its default clock and voltage.

openocd quirks that `device.py` works around:

* The RP2040's target script exits after a rescue reset. `device.py` connects again, to core 0 only
  (`USE_CORE 0`), and enables XIP reads through the bootrom (`IF`, `CX`).
* Large byte-wise reads crash it on RISC-V, so reads are chunks of 32-bit words.
* Its RTT commands are missing on RISC-V, so the RTT buffer is read directly.
* Connecting to an RP2350 that runs the other architecture's firmware can fail until the board is
  power cycled while no openocd is running. `device.py install` then works.
* Its RISC-V target stops the HDMI output of a running RISC-V firmware when it connects, so a
  standalone firmware can't be watched that way.


## Standalone start

At power-up, the bootrom starts the loader (`loader.cpp`, the `mite_loader` program), an ordinary
flash program. The loader checks the installed firmware. It's stored as an image of what the
firmware loads into SRAM: a header page, then the segments' data. The header is written last, so an
interrupted write leaves no valid image. The cold code in flash must match too. If either check
fails, the loader idles.

Otherwise the loader copies the segments into SRAM, over its own code and data but not its stack
(`device.py` checks that the image leaves the stack alone), and starts the firmware:

* on the RP2040, by jumping to its entry point, with interrupts disabled
* on the RP2350, by rebooting into the RAM image through the bootrom, which switches to RISC-V if
  the image is built for it

A marker in watchdog scratch register 0, which survives the reset, tells the firmware what started
it. `device.py` sets its own marker, and the firmware then waits for its commands. Otherwise the
loader sets the standalone marker, and the firmware starts in Home with the standalone defaults.

### UF2

The `mite_uf2` target (`scripts/make_uf2.py`) makes `mite.uf2`, for boards without a probe. It holds
what `install` writes: the loader, the cold code, the image, the header database and, on boards with
Bluetooth, the wireless chip firmware. The bootrom writes it to flash when the file is copied to the
board's USB drive. The ROM cache and the FDS BIOS stay as they are.

The bootrom writes in file order, so the image's header page isn't last. But the header holds the
CRCs of the rest, so an interrupted copy leaves an image that the loader refuses.

The file holds whole sectors. The RP2040's bootrom erases a sector only at every 16th block of the
file: the sector that this block goes to. If a sector's data started in the middle of such a group
of 16 blocks, the sector would be erased only at the next group, wiping the pages already written to
it. Usual UF2 files fill the flash from its start without gaps, so their sectors line up with the
groups anyway.

A build for pico-bootLoader fills the gaps too: pico-bootLoader compares the file with all the flash
it spans, by CRC, and would otherwise write it again at every start.
