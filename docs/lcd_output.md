# LCD output

This output drives an LCD panel over SPI: 240x320 glass in portrait, with an ILI9341 or ST7789
controller, or 240x240 glass with an ST7789. The NES picture is 256 pixels wide, so either shows the
middle 240 columns and cuts 8 pixels on each side, about what a TV hides.
[boards.md](boards.md#raspberry-pi-pico-boards) lists the pins.

The code is in `src/platform/pico/video/lcd.cpp`. Like HDMI and composite, it reads the shared frame
buffer, which also paces the emulator ([firmware.md](firmware.md#two-cores-one-frame-buffer),
[fast_forward.md](fast_forward.md)), and unpacks lines with
`src/platform/mcu/video/output_line.inc`. Sound goes through I2S or PWM
([audio_output.md](audio_output.md)).


## Modules

Modules bring out different pins. Besides power and the backlight, they all have the clock (SCK or
SCL), the data to the panel (SDI, SDA or MOSI) and the data/command select (DC). The others may be
missing:

* **Data from the panel** (SDO or MISO). Without it, the panel answers on SDA, which then carries
  data both ways.
* **Chip select** (CS) and **reset** (RES or RST). A module needs at least one of them: without
  both, a restart in the middle of a transfer would leave the panel out of step with the bits.

The board file gives all six pins, and those that a module lacks stay unconnected. At startup, the
firmware resets the panel with its pin and with a command.

The firmware can't identify the module: the ID of a controller may be its factory default (the
ILI9341 tested answers 0), and says nothing of the glass. So CMake options describe it, and the
build folder keeps them:

* `MITE_LCD_CONTROLLER`: `ili9341` (the default) or `st7789`.
* `MITE_LCD_OFFSET_TOP`: the panel line of the top row, 0 by default. On 240x320 glass, 40 centers
  the picture.
* `MITE_LCD_INVERT_COLORS` and `MITE_LCD_SWAP_RED_BLUE`, off by default. The 240x240 ST7789 tested
  needs its colors inverted.

The startup log gives the ID, to help look up a module.


## The problem: tearing

The panel keeps the picture in its own memory and redraws the glass from it, line by line, at a pace
set by its own oscillator. If a frame is written while the panel redraws, the screen shows the old
frame on one side of the point where they cross and the new frame on the other. This is tearing, and
scrolling makes it obvious. As the two clocks never match, the tear also drifts.

Panels have a pin (TE) that pulses when a redraw starts, but the common modules don't bring it out.
The panel can also report which line it is redrawing, over SPI, and the firmware uses that instead.


## How the firmware avoids it

**Stay behind the redraw.** Both controllers redraw 320 lines plus some blank ones in about a frame,
while the rows of the picture arrive at the NES pace, 240 rows in 262 lines. So the redraw moves
faster than the rows. If row 0 goes out just after the redraw has passed the top of the picture, the
redraw pulls ahead and the two never meet, as long as the last row goes out before the next redraw
reaches it. On the ILI9341, that leaves a window of about half a frame for row 0. Where the picture
sits on the panel moves the window, not its length.

**The panel keeps its pace, and the output follows it.** Rewriting the panel timing disturbs its
picture: on the ST7789, adjusting it every other frame made scrolling look like 30 fps, and the
picture flicker. So the timing is set once, and between frames, core 1 reads which line the panel is
redrawing and lengthens or shortens the output lines by a few cycles, so that the next frame starts
on target. Each frame corrects half the error, plus a slowly growing share that matches the pace of
the panel. Should its clock drift by more than about 0.4%, a line moves from or to the blank lines
after the picture (the front porch), at the cost of a possible glitch.

A PWM slice marks each line, as the HDMI and composite signals do, so fast-forward and pacing work
as with the other outputs. Frames last up to about 0.6% longer or shorter than on the NES, and the
emulator and its sound follow them (`output_frame_cycles()`).

**Frames start late in the window.** A row shows when the next redraw reaches it, so the later a
frame starts, the sooner it shows. The target sits near the end of the window, with a margin for the
error of the sync, which shows frames about 4 ms sooner on average than the middle of the window.

**The rate is set at startup.** Panel oscillators vary a lot: the ILI9341 tested ran 18% faster than
its datasheet says, and the clock of the ST7789 varies by about 0.4% from one start to the next. So
the firmware times a few redraws at the slowest setting, picks the clocks per line that leave room
for blank lines, and times the redraws again, as the line time doesn't quite scale with the clocks
per line. Then it sets the porches that bring a redraw closest to a frame, and starts the output
when the panel reaches the line that puts the first frame on target. If the panel doesn't answer,
the firmware skips the sync, and the picture may tear.

As with composite, core 1 encodes each row during the line before, and the line IRQ starts the DMA
on it.


## SPI

The output uses one of the chip's SPI blocks to write the pixels and the commands. It keeps the
panel selected throughout the frame, so it needs an SPI instance of its own, separate from that of
the SD card.

* **Clock.** A row of 240 pixels must go out within a line of 63.5 µs. Dividing the 252 MHz system
  clock by 4 gives 63 MHz, which takes 61 µs, while the next divider, 6, would take too long. So in
  LCD builds the peripheral clock, which the SPI divides, runs at the system clock instead of the 48
  MHz that the SDK picks. ILI9341 panels take 70 MHz or more for writes, far above the 10 MHz in
  their datasheet.
* **Mode 3.** In this mode the SPI block sends frames back to back. In mode 0 it pauses between them
  to pulse its chip select, and a row would no longer fit in a line.
* **16-bit frames for pixels.** One frame per pixel halves the DMA transfers. The write command goes
  out in a 16-bit frame too, after a NOP, since the panel reads commands a byte at a time.
* **Reads in software.** The SPI block receives only on its MISO pin, while a module without SDO
  answers on SDA. So for a read, the firmware drives the clock itself and reads both data pins, the
  unwired one pulled low. Without a chip select, the panel takes commands again only after exactly
  the bits of its reply, so the firmware clocks exactly those.
* **Quirks of the replies.** A reply follows a single dummy bit, not the dummy byte that the
  datasheets show for parallel interfaces. The ST7789 answers with the line at its previous read, so
  the firmware reads twice. And a read now and then comes out a little low, so the startup timing
  only takes a large drop for a new redraw, and the sync limits what one read changes.


## Limits

* Another controller needs its setup, line and porch commands in `lcd.cpp`, and a value of
  `MITE_LCD_CONTROLLER`. It must report its line over SPI and take a 63 MHz clock.
* The rows go out in the order in which the panel redraws its lines, as that keeps the lag low. So
  the picture isn't rotated: mount the module to suit the panel.
* The scaling mode and the scanlines don't apply, so the menus hide them. The light gun needs a CRT.
* The first and last overlay columns fall outside the 240 shown. The menus center their text, so
  only the widest lines lose a character at each end.
