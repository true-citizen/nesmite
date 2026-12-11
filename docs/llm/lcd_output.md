# LCD output

This output drives an LCD module over SPI: a panel of at least 240x240 pixels with an ILI9341 or
ST7789 controller, in portrait. The NES picture is 256 pixels wide, so the panel shows the middle
240 columns and cuts 8 pixels on each side, about what a TV hides.
[setup/lcd_video.md](../setup/lcd_video.md) covers the wiring and the build.

The code is in `src/platform/pico/video/lcd.cpp`. Like HDMI and composite, the output reads the
shared frame buffer, which paces the emulator
([firmware.md](firmware.md#two-cores-one-frame-buffer), [fast_forward.md](fast_forward.md)), and
unpacks lines with `src/platform/mcu/video/output_line.inc`. Sound goes through I2S or PWM
([audio_output.md](audio_output.md)).


## Modules

Every module brings out the clock (SCK or SCL), the data to the panel (SDI, SDA or MOSI) and the
data/command select (DC). The other pins may be missing:

* Without **data from the panel** (SDO or MISO), the panel answers on SDA, which then carries data
  both ways.
* **Chip select** (CS) or **reset** (RES or RST) may be missing, but not both: after a restart in
  the middle of a transfer, one of them is needed to bring the panel back in step with the bits.

The board file names all six pins, and those a module lacks stay unconnected. At startup, the
firmware resets the panel with its pin, then by command.

The firmware can't identify the module: a controller ID may be a factory default (the ILI9341 tested
answers 0), and says nothing of the glass. So CMake options describe the module, and the build
folder keeps them: the controller (`MITE_LCD_CONTROLLER`), the panel line of the top row
(`MITE_LCD_OFFSET_TOP`, 40 to center the picture on 240x320 glass), and the colors
(`MITE_LCD_INVERT_COLORS`, `MITE_LCD_SWAP_RED_BLUE`). The 240x240 ST7789 tested needs inverted
colors. The startup log gives the ID, to help look up a module.


## Tearing

The panel keeps the picture in its own memory and redraws the glass from it, line by line, paced by
its own oscillator. A frame written during a redraw shows the old frame on one side of the point
where they cross and the new frame on the other. This tear is obvious when a game scrolls, and it
drifts, as the two clocks never match.

Panels have a pin (TE) that pulses when a redraw starts, but common modules don't bring it out.
Instead, the firmware asks the panel over SPI which line it is redrawing.


### Staying behind the redraw

A redraw covers 320 lines plus a few blank ones in about a frame, while the NES sends its 240 rows
over 262 lines. So the redraw moves faster than the rows: if row 0 goes out just after the redraw
has passed the top of the picture, the redraw pulls ahead and the two never meet, as long as the
last row goes out before the next redraw reaches it. These two limits leave a window for row 0.
Where the picture sits on the panel shifts the window without changing its length.

A row shows when the next redraw reaches it, so the later a frame starts in the window, the sooner
it shows. The output aims near the end of the window, with a margin for the error of the sync.


### Following the panel

Rewriting the panel timing disturbs the picture: on the ST7789, adjusting it every other frame made
scrolling look like 30 fps, and the picture flicker. So the panel keeps its timing, and the output
follows it.

A PWM slice marks each line, as the HDMI and composite signals do, so fast-forward and pacing work
as with the other outputs. Between frames, core 1 reads which line the panel is redrawing and
lengthens or shortens the output lines by a few cycles, to start the next frame on target. Each
frame corrects half the error, plus a slowly learned share that matches the pace of the panel. If
the panel clock drifts by more than about 0.4%, a line moves to or from the blank lines after the
picture (the front porch), possibly with a glitch.

Frames thus last up to about 0.6% longer or shorter than on the NES, and the emulator and its sound
follow them (`output_frame_cycles()`).

As with composite, core 1 encodes each row during the line before, and the line IRQ starts the DMA
on it.


### Startup

Panel oscillators vary a lot: the ILI9341 tested ran nearly 20% faster than its datasheet says, and
the ST7789 clock varies by about 0.4% from one start to the next. So the firmware times a few
redraws at the slowest setting, picks the most clocks per line that still fit the panel lines and
the blank lines in a frame, and times the redraws again, as the line time doesn't quite scale with
the clocks per line. It then sets the porches that bring a redraw closest to a frame, and starts the
output when the panel reaches the line that puts the first frame on target.

If the panel doesn't answer, the firmware skips the sync: the picture may tear and stutter, and Home
shows a warning.


## SPI

The output uses an SPI block of its own to send the pixels and commands, as it keeps the panel
selected throughout the frame. The SD card needs the other one.

* **Clock.** A row of 240 pixels must go out within a line of 63.5 µs. The 252 MHz system clock
  divided by 4 gives 63 MHz, which sends a row in 61 µs, while the next divider, 6, would be too
  slow. The SPI divides the peripheral clock, so LCD builds run that at the system clock instead of
  the 48 MHz that the SDK picks. The ILI9341 panels tested take 70 MHz or more for writes, far above
  the 10 MHz in their datasheet.
* **Mode 3.** In this mode the SPI block sends frames back to back. In mode 0 it pauses between
  frames to pulse its chip select, and a row would no longer fit in a line.
* **16-bit frames for pixels.** One frame per pixel halves the DMA transfers. The write command goes
  out in a 16-bit frame too, after a NOP, as the panel reads commands a byte at a time.
* **Reads in software.** The SPI block receives only on its MISO pin, while a module without SDO
  answers on SDA. So for a read, the firmware drives the clock itself and reads both data pins, the
  unwired one pulled low. Without a chip select, the panel takes commands again only after exactly
  the bits of its reply, so the firmware clocks exactly those.
* **Reply quirks.** A reply follows a single dummy bit, not the dummy byte that the datasheets show
  for parallel interfaces. The ST7789 answers with the line latched at its previous read, so the
  firmware reads twice. A read sometimes comes out a little low, so the startup timing counts a new
  redraw only on a large drop, and the sync limits how much one read can change.


## Limits

* Another controller needs its setup, line and porch commands in `lcd.cpp`, and a value of
  `MITE_LCD_CONTROLLER`. It must report its line over SPI and take a 63 MHz clock.
* The picture isn't rotated: rows go out in the order the panel redraws its lines, which keeps the
  lag low. Mount the module to suit the panel.
* The scaling mode and the scanlines don't apply, so the menus hide them.
