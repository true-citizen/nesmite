# LCD output

This output drives an LCD panel over SPI: for now an ILI9341, with 240x320 pixels, mounted in
portrait. The NES picture is 256 pixels wide, so the panel shows the middle 240 columns and cuts 8
pixels on each side, about what a TV hides. Black bands fill the 40 rows above and below the
picture. [boards.md](boards.md#raspberry-pi-pico-boards) lists the pins.

The code is in `src/platform/pico/video/lcd.cpp`. Like HDMI and composite, it reads the shared frame
buffer, which also paces the emulator ([firmware.md](firmware.md#two-cores-one-frame-buffer),
[fast_forward.md](fast_forward.md)), and unpacks lines with
`src/platform/mcu/video/output_line.inc`. Sound goes through I2S or PWM
([audio_output.md](audio_output.md)).


## The problem: tearing

The panel keeps the picture in its own memory and redraws the glass from it, line by line, at a pace
set by its own oscillator. If a frame is written while the panel redraws, the screen shows the old
frame on one side of the point where they cross and the new frame on the other. This is tearing, and
scrolling makes it obvious. As the two clocks never match, the tear also drifts.

Panels have a pin (TE) that pulses when a redraw starts, but the common modules don't bring it out.
The panel can also report which line it is redrawing, over the SPI data-in line, and the firmware
uses that instead.


## How the firmware avoids it

**Stay behind the redraw.** In portrait, a redraw covers 320 lines plus a few blank ones in about a
frame, while the rows of the picture arrive at the NES pace, 240 rows in 262 lines. So the redraw
moves faster than the rows. If row 0 goes out just after the redraw has passed the top of the
picture, the redraw pulls ahead and the two never meet, as long as the last row goes out before the
next redraw reaches it. That leaves a window of 8 to 14 ms in each 16.6 ms frame for row 0,
depending on the blank lines.

**The output keeps NES timing, and the panel follows it.** A PWM slice marks each line, as the HDMI
and composite signals do, so sound, fast-forward and pacing work as with the other outputs. Between
frames, core 1 reads which line the panel is redrawing, and adds or removes blank lines after the
picture (the front porch) to move the next redraw toward its target. Each frame corrects half the
error, plus a slowly growing share that cancels the drift of the panel clock. The panel settles in a
fraction of a second.

**Frames start late in the window.** A row shows when the next redraw reaches it, so the later a
frame starts, the sooner it shows. The target sits near the end of the window, with a margin for the
error of the sync, which shows frames about 4 ms sooner on average than the middle of the window.

**The rate is set at startup.** Panel oscillators vary a lot: the one tested ran 18% faster than its
datasheet says. So the firmware times a few redraws first, then sets the clocks per line and the
porches that make a redraw last as long as a frame, leaving room to shorten the front porch. If the
panel doesn't answer, because its data-out pin isn't wired, the firmware skips the sync and the
picture may tear.

As with composite, core 1 encodes each row during the line before, and the line IRQ starts the DMA
on it.


## SPI

The output uses one of the chip's SPI blocks, which both writes the pixels and reads the panel line.
It keeps the panel selected throughout the frame, so it needs an SPI instance of its own, separate
from that of the SD card.

* **Clock.** A row of 240 pixels must go out within a line of 63.5 µs. Dividing the 252 MHz system
  clock by 4 gives 63 MHz, which takes 61 µs, while the next divider, 6, would take too long. So in
  LCD builds the peripheral clock, which the SPI divides, runs at the system clock instead of the 48
  MHz that the SDK picks. ILI9341 panels take 70 MHz or more for writes, far above the 10 MHz in
  their datasheet. Commands and reads use a 64th of the system clock, as reads need a slow one.
* **Mode 3.** In this mode the SPI block sends frames back to back. In mode 0 it pauses between them
  to pulse its chip select, and a row would no longer fit in a line.
* **16-bit frames for pixels.** One frame per pixel halves the DMA transfers. The write command goes
  out in a 16-bit frame too, after a NOP, since the panel reads commands a byte at a time.
* **Reading the line.** The value comes after a single dummy bit, not the dummy byte that the
  datasheet shows for parallel interfaces.


## Limits

* Only the ILI9341 is supported for now. Another model needs its own setup and refresh commands, in
  the panel model section of `lcd.cpp`, and must report its line over SPI and take a 63 MHz clock.
* The scaling mode and the scanlines don't apply, so the menus hide them. The light gun needs a CRT.
* The first and last overlay columns fall outside the 240 shown. The menus center their text, so
  only the widest lines lose a character at each end.
* The picture may tear for a moment at startup, until the sync settles.
