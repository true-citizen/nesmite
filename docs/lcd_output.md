# LCD output

This output drives an LCD on the board itself: an ILI9341 panel with 240x320 pixels, wired over SPI
and mounted in portrait. The NES picture is 256 pixels wide, so the panel shows the middle 240
columns and cuts 8 pixels on each side, about what a TV hides. Black bands fill the 40 rows above
and below the picture. [boards.md](boards.md#raspberry-pi-pico-boards) lists the pins.

The code is in `src/platform/pico/video/lcd.cpp`. Like HDMI and composite, it reads the shared frame
buffer, which also paces the emulator ([firmware.md](firmware.md#two-cores-one-frame-buffer),
[fast_forward.md](fast_forward.md)), and unpacks lines with
`src/platform/mcu/video/output_line.inc`. Sound goes through I2S or PWM
([audio_output.md](audio_output.md)).


## The problem: tearing

The panel keeps the picture in its own memory and redraws the glass from it, line by line, at a pace
set by its own oscillator. If a new frame is written while the panel redraws, the screen shows the
old frame on one side of the point where they cross and the new frame on the other. This is tearing,
and scrolling makes it obvious. Since the two clocks never match, the tear also drifts.

Many panels have a pin (TE) that pulses when a redraw starts, but most modules don't connect it. The
panel can also report which line it is redrawing, over the SPI data-in line, and the firmware uses
that instead.


## How the firmware avoids it

**Stay behind the redraw.** In portrait, a redraw covers 320 lines plus some blank lines in about a
frame. The rows of the picture arrive at the NES pace, 240 rows out of 262 lines. So the redraw
always moves faster than the rows. If row 0 goes out just after the redraw has passed the top of the
picture, the redraw pulls ahead and the two never meet. The last row only has to go out before the
next redraw reaches it. That gives a window of 8 to 14 ms in each 16.6 ms frame, depending on the
number of blank lines.

**The output keeps NES timing, and the panel follows it.** A PWM slice marks each line exactly, as
the HDMI and composite signals do: 262 lines of 16004 cycles at 252 MHz, or 60.099 frames per
second. Sound, fast-forward and pacing then work as with the other outputs. Between frames, core 1
reads which line the panel is redrawing, and adds or removes blank lines after the picture (the
front porch) to move the next frame toward its target. Each line of porch changes the redraw time by
about 0.3%. The correction covers half the error each frame, plus a slowly growing share that
cancels the drift of the panel clock, which changed by 1.5% between two runs. The panel settles in a
fraction of a second.

**Frames start late in the window.** A row shows when the next redraw reaches it, so the later a
frame starts, the sooner it shows. The target sits about 1.3 ms before the end of the window, which
cuts the delay by about 4 ms on average compared with the middle. The bottom row then shows about
1.3 ms after it goes out and the top row about 5 ms after, as the redraw runs faster than the rows.

**The rate is set once, at startup.** Panel oscillators vary a lot: the one tested ran 18% faster
than the datasheet says. So the firmware times a few redraws first, then chooses the clocks per line
and the porches that make a redraw last as long as a frame, leaving room to shorten the porch. If
the panel doesn't answer, because its data-out pin isn't wired, the firmware skips the sync and the
picture may tear.

Sending a row of 240 pixels takes 61 µs at 63 MHz, which fits in a line of 63.5 µs. As with
composite, core 1 encodes each row during the line before, and the line IRQ starts the DMA on it.


## SPI

The output uses the SPI block of the chip rather than the PIO, as it also reads the panel line. It
needs an SPI instance of its own, separate from the SD card.

* **Clock.** In LCD builds the peripheral clock runs at the system clock, since the SDK default, 48
  MHz, is too slow. The SPI divides it by 4 for pixels, which gives 63 MHz, and by 64 for commands
  and reads, which the panel can't take as fast. The divider only takes even values, so the next
  step up would be 126 MHz, which no panel handles. Panels take 70 MHz or more for writes, far above
  the 10 MHz in the datasheet.
* **Mode 3.** In this mode the SPI block sends frames back to back. In mode 0 it raises the chip
  select between them.
* **16-bit frames for pixels.** One frame per pixel halves the DMA transfers. The write command goes
  out in a 16-bit frame too, after a NOP, since the panel reads commands a byte at a time.
* **Reading the line.** The value comes after a single dummy bit, not the dummy byte that the
  datasheet shows for parallel interfaces.


## Limits

* The scaling mode and the scanlines don't apply, so the menus hide them. The light gun needs a CRT.
* The first and last overlay columns fall outside the 240 shown. The menus center their text, so
  only the widest lines lose a character at each end.
* The picture may tear for a moment at startup, until the sync settles.
* Only the ILI9341 is supported. Modules with an ST7789 can't report the line over their SPI pins,
  so the picture would tear.
