# HDMI output

The RP2040 has no hardware for HDMI. The RP2350 has the HSTX (high-speed transmit), which shifts out
pixels and encodes them itself, but it only reaches GPIO 12-19. So the firmware has two drivers, and
the build picks one from the board's pins:

* **From the PIO**, as [PicoDVI](https://github.com/Wren6991/PicoDVI) does: PIO state machines shift
  out the bits, the DMA feeds them, and core 1 turns each NES line into what they send. It works on
  any GPIOs, so on every board, including the RP2350-PiZero, whose HDMI port is on GPIO 32-39. It
  sends 640x480 only.
* **From the HSTX**, on the RP2350 boards with HDMI on GPIO 12-19: the Feather RP2350, the Metro
  RP2350, the Fruit Jam, and a Pico 2 with a DVI sock or in a PicoNES. Core 1 only writes RGB
  pixels. It needs half the RAM, leaves the PIO and 4 DMA channels free, and shows the colors
  exactly. It can also send 1280x720 ([720p](#720p)).

NESmite has its own drivers rather than a library's, so that they can be tuned freely. A board
without an HDMI port can take a DVI sock
([setup/raspberry_pi_pico.md](../setup/raspberry_pi_pico.md#hdmi)), or use composite video
([composite_output.md](composite_output.md)).

The code is in `src/platform/pico/video/`: `hdmi_pio.cpp`, `hdmi_hstx.cpp`, and what they share in
`hdmi_signal.inc` and `hdmi_output.inc`. What HDMI shares with composite is in
`src/platform/mcu/video/`: the frame buffer between the two cores
([firmware.md](firmware.md#two-cores-one-frame-buffer)) and the line's unpacking
(`output_line.inc`). The sound goes over HDMI, or over I2S or PWM
([audio_output.md](audio_output.md)).


## The signal

HDMI sends each pixel as three 10-bit symbols, one per color lane (blue, green and red, with the
syncs on blue), and a clock on a fourth wire pair. The encoding, TMDS, keeps each wire's 1s and 0s
balanced. It tracks how many more 1s than 0s it has sent so far (the disparity), and picks each
symbol to bring that back toward 0.

The firmware sends one of two standard modes at 60 Hz (`HDMI_MODES` in `hdmi_signal.inc`), with the
NES picture centered: 640x480 (480p), each NES pixel doubled both ways, or 1280x720 (720p), tripled.
A lane carries 252 Mb/s at 480p, 744 at 720p. From the PIO, the system clock is 10 times the pixel
clock (252 MHz). From the HSTX, it's 288 MHz at either resolution.

### From the PIO

A PIO state machine per lane shifts out one bit per system clock cycle. That ties the system clock
to the bit rate, 252 MHz at 480p, so it can't send 720p. A fourth state machine makes the clock, a
tenth as fast. On the RP2040, PWM makes it instead, leaving room for I2S.

Per lane, a DMA data channel feeds the state machine. It is chained to a control channel, which
loads it with the line's next segment: porch, sync, packet or picture. Each kind of line (a picture
row, a black row, the blank, the vertical sync) has its list of segments, built at startup. As a
line's picture starts, an IRQ points the control channels to the list for the next line.

### From the HSTX

The HSTX shifts out 2 bits per lane per cycle of its clock: 5 cycles per pixel, so 126 MHz at 480p
and 372 MHz at 720p. Taken from the system clock, that clock held the CPU at 372 MHz for 720p, which
needed 1.30 V (at 1.25 V, a game froze within seconds). So the USB PLL makes it instead, and the CPU
runs at 288 MHz and 1.20 V at either resolution, with more fast-forward headroom at 480p. USB, the
ADC and the peripherals move to the system PLL (`setup_clocks()` in `main.cpp`). The USB PLL then
runs past its rated 48 MHz, as the system PLL already runs past its 150 MHz. A line is no longer a
whole number of CPU cycles, so the output's timing rounds it (`hdmi_timing()` in `output.hpp`).

A single DMA channel feeds it commands with a pixel count: RGB words, which it encodes, or raw
symbols for the blanking and the islands. A control channel and the line IRQ manage its lists as in
the PIO driver. Core 1 writes RGB words, so none of the PIO tricks are needed.


## Wide scaling

NES pixels are a little wider than tall (8:7). Pixel perfect scaling shows them square, Wide scaling
at their shape: it shows each group of 7 NES pixels as 8 output pixels per row of a NES line (16 at
480p, 24 at 720p). At either resolution, 7 is the smallest group that ends on an output pixel's
edge. Where an output pixel lies over the edge between two NES pixels, it mixes them by the part of
it each covers, and the second half of a group mirrors the first. At 720p, a quarter of the output
pixels mix, against 3/8 at 480p, so edges are sharper. The HSTX driver mixes RGB values, the PIO one
uses a table ([below](#wide-scalings-mixed-pixels)).

Making each NES pixel a whole number of output pixels wide instead (2 or 3 at 480p) shimmered while
scrolling: a thin object's brightness and position wobbled. Snapping near-pure mixes to the nearer
NES pixel brings some of that back, for little sharpness. Mixing in linear light rather than on the
colors' gamma-encoded values would keep a scrolling line's brightness steady (at 720p it varies by
about 6%), but needs tables that scratch X has no room for.


## Scanlines

* **Black scanlines** cost no RAM or encoding, only one more DMA block in their line's list. A black
  row sends the usual preamble and guard band, then the DMA reads one black word throughout its
  picture. They show over the menus too, as over a game's own text.
* **Dimmed scanlines** scale each line's unpacked pixels a second time, from a copy of its colors at
  half brightness (`dimmed_colors`), into two more line buffers. The copy is updated with the
  colors, whether it shows or not. Only the RP2350 has them: the RP2040's core 1 lacks the time, and
  shows black scanlines in any scanline mode.
* **At 720p**, a NES line has three rows, and a single dark row looked too thin. So the first row is
  black too in either mode, which leaves the bright row in the middle.


## Turning a line into symbols (PIO)

Core 1 has the time of two output lines to encode each NES line: 16,000 cycles. Three ideas keep the
work within that.

**A color is encoded once, not per pixel.** Core 1 keeps the symbols of the line's colors in a table
(`lane_colors`). It rebuilds only the colors that changed, or all of them when the emphasis, the
palette or the menu's dimming changes. It updates the table for the next line right after encoding
the current one, ahead of the next line's window, and checks again in the window in case core 0
changed the colors since. For a frame's first line, it updates the table 2 lines early, once it has
taken the frame's overlay and palette: a full rebuild in the window made that line late when a menu
opened.

**A doubled pixel doesn't depend on the pixels before it.** A TMDS symbol normally depends on the
disparity that all the symbols before it left. A color would then have several encodings, and
encoding a line would be a chain from pixel to pixel. Instead, a doubled pixel is sent as its value
rounded down to even, then the odd value above: half a step off. From a disparity of 0, the standard
encoder balances such a pair exactly, in either order (PicoDVI's observation, checked here at
compile time). So the disparity is back at 0 after each pixel, and a color is one 32-bit word per
lane. Blue and red send their pair odd value first, opposite to green, which mostly cancels the
brightness step between the halves that some displays showed. Tracking the disparity instead took
about 12 KiB of tables. Without it, encoding a line is about a third faster, and a full rebuild of
the colors 3 to 4 times faster. The borders never change either, so they're only written when the
scaling changes.

**The line is unpacked first, then scaled.** Unpacking turns each pixel into a byte: the offset of
its color in the table. The menu text is drawn into these bytes, with its colors after the game's 32
in the same table. Scaling then looks up each pixel's word in each lane. Unpacking first costs
nothing: on the M33 and RISC-V, it's slightly faster than unpacking while scaling. The RP2040's M0+
has too few registers for three lanes at once, so it scales one lane at a time.

Cropping the overscan writes black over it: whole lines at the top and bottom, and the sides too if
all four borders are cropped. Zooming in instead was rejected, as 480 rows can't show 224 lines
evenly.

A black scanline row reads the black pair `TMDS_PAIRS[0]`. Its IRQ comes after the preamble, and
waits for all lanes to reach the black block.

### Wide scaling's mixed pixels

The mixes are 2/8, 4/8 or 7/8: eighths close to 2/7, 4/7 and 6/7. The word over an edge holds two
different symbols, which the doubled-pixel trick can't produce. It comes from a table
(`edge_pairs`), built at startup and indexed by the two pixels' levels, in 16 steps. Each entry is a
pair of standard symbols within 5 (of 255) of the values wanted, chosen so that they balance. As
only edge pixels carry this error, it doesn't show. Where the two pixels match in a lane, the word
is the plain color, so flat areas keep their exact colors. Mixing whole words (two output pixels)
needed no table, but blurred the picture.

The pairs must be ones that the standard encoder itself would send. Some displays lose the signal
over symbols that decode fine but that the standard encoder wouldn't send there: balanced symbols it
never makes, symbols mixed from two different pairs, or a pair in an order it wouldn't send. So each
pair is one the encoder sends in either order from a disparity of 0, which costs no precision, and
the swapped order serves the mirrored half of a group.


## Sound and packets

HDMI carries sound and information in data islands: packets sent in the horizontal blanking, each
between a preamble and guard bands. Every line carries one island, so that all lines' lists have the
same segments. It holds audio samples, a packet that describes the picture or the sound, one that
lets the display rebuild the audio clock, or nothing (a null packet). With I2S or PWM, the islands
carry no audio. At 480p each island sits in the sync pulse, and at 720p after it, as the pulse is
too short.

* **Audio** is 48 kHz, the same mono samples on both channels, in full packets of 4 samples. Core 1
  encodes them in the line's IRQ, a line at a time. pico_hdmi found that preparing them ahead of the
  beam breaks when the other core stalls. Lines with too few samples due send a null packet.
* **Samples wait** during the lines that carry other packets, and during the vertical sync: packets
  sent then would have to carry the sync's level in their headers, which are encoded at startup.
  That's a line or two, which the display's buffer absorbs, as it plays them at the rate the clock
  packets set.
* **The samples** come from the board's queue ([audio_output.md](audio_output.md#the-boards-queue)).
  The emulator runs one NES frame per output frame, so the sound plays 0.16% low (60.00 Hz rather
  than the NES's 60.10 Hz).
* **The other packets** are encoded once, at startup, as are the audio packets' headers and fixed
  bytes. The AVI InfoFrame, sent every frame, gives the picture's format and marks it as a game, so
  that displays may cut their delay. Another InfoFrame requests ALLM (Auto Low Latency Mode): a TV
  tested needed it to switch to its game mode. An audio InfoFrame follows, and the audio clock
  packet goes out about every millisecond.
* **Strict TVs** need, in HDMI mode, the video preamble and guard band before each line's picture,
  the islands' preambles and guard bands, and an AVI InfoFrame every frame or two. Some also need
  pull-ups on the DDC wires (the display's control bus). Not every board has them, so the firmware
  enables the chip's own on the DDC pins named by the board file.


## The deadline

A NES line must be encoded between the IRQs of the output lines before it shows: two, or three at
720p. A late line doesn't break the signal: it shows partly old pixels, those of the line two above.
`device.py` reports how many there were (`output_late_lines()`), normally none. With `--verify`, the
RP2040 may show a few, as the hashing competes for the frame buffer's bank.

Core 1's heaviest work comes from Wide, from lines whose colors all change, and on the RP2350 from
dimmed scanlines. The menu's text adds a little.

Core 1 must not compete with core 0 for memory. Its code, the tables it reads per pixel, what the
DMA reads throughout the blanking, and its stack all sit in scratch X, 8 KiB that core 0 never
touches ([firmware.md](firmware.md#ram)). The rest of its data is with core 0's data in SRAM4-7, or
on the RP2040 in SRAM0, a bank of its own.

* **Calls out of scratch X** fetch code from core 0's banks. On the M0+, a division once called the
  SDK's divider wrapper there, which slowed the color rebuild enough to make lines late. So
  `check_core1_calls.py` fails the build over such calls.
* **Inlining.** GCC with LTO inlined a `__scratch_x` function into its caller in main RAM, which
  dropped its section. Mark such functions `MITE_NEVER_INLINE`, and check with
  `objdump -j .scratch_x`.
* **Space** is short. `-O3` makes the line IRQ about 20% faster than `-O2`. So rather than building
  core 1's code for size, the loops that don't run per pixel are told not to unroll
  (`#pragma GCC unroll`).
* **Between lines**, core 1 sleeps until the DMA's IRQ (`__wfe()`). Polling `line_count` instead
  cost core 0 about 2%.

Core 0 pays little for the output: some bus contention, mostly from the DMA.

### Measuring core 1

Enable core 1's cycle counter in `start_signal()`: the DWT, `mcountinhibit` and the RP2040 SysTick
are per core, and `main()` only enables core 0's. Subtract the IRQ time from regions it can
interrupt. Counters inside the IRQ handler miss its entry and exit, which take longer on RISC-V,
whose IRQs go through the SDK's dispatcher (`isr_riscv_machine_external_irq`).

To measure its stack, fill it (`__StackOneBottom` to `__StackOneTop`) with a pattern before
`output_start()`, and count what's left after a run.


## 720p

Displays scale 640x480 softly. At 1280x720, each NES pixel is tripled, and 1440p and 4K displays
scale the picture evenly: it looks visibly sharper. Some TVs also show it with less lag. The HSTX
boards offer it in Settings ([ui.md](ui.md#home)).

It's harder to drive. The pins need 12 mA, and with three times 480p's bit rate, the signal has less
margin for the wiring: depending on the cables and adapters, some displays show noise or don't sync.
So 480p stays the default.

The board switches live, between two frames of Home (`output_set_resolution()`): core 1 stops the
DMA and the HSTX at the start of its next frame, then starts them as at startup, the USB PLL set for
the new resolution, and the frames carry on. I2S or PWM audio plays on, then follows the frame rate,
0.2% higher at 720p. Home then asks whether to keep it, and goes back after 10 seconds, so a display
that can't show it doesn't leave the player stuck. The settings file only gets a resolution once
kept, so cutting the power during the question goes back too.

Resetting core 1 instead would be simpler, but after the reset the RISC-V cores missed the line IRQ
for lines at a time (the cause wasn't found), and the DMA ran off its lists.

At power-up, the board starts at the settings file's resolution, or 480p without a card.

The HSTX's driver copies the mode it sends into its state. Only `scale_line()` is compiled for each,
as its loops unroll by the scale. The line buffers have room for 1280 pixels at either resolution.
The pixel clock is 0.2% above the standard, which no PLL setting makes: displays accept it, and the
audio clock packets follow it.


## Signal quality

* **From the PIO, the clock phase** against the data varies by build on the RP2040, as PWM starts a
  few cycles after the lanes. DVI allows it: receivers align each lane themselves.
* **The DMA must not read flash** while the output runs. Its reads go out one at a time, so the
  lanes' reads wait behind each flash cache miss. A lane that runs dry stays a few pixels behind the
  others: garbled colors, or no signal if it's lane 0. Polling a DMA channel in a tight loop also
  delays the control channels, which write to the DMA's registers.
* **Bus priority** for core 0 (`busctrl_hw->priority`) saved as much as separating code and data,
  but starved the DMA, and the picture wobbled. To find what makes a picture wobble, run one variant
  at a time and look.
* **The system clock**, 252 MHz from the PIO and 288 MHz from the HSTX, is stable at 1.20 V.
* **Pin drive:** fast slew, for a steadier signal. 2 mA is enough at 480p, 720p needs 12 mA.


## Working on it

* **Rule out the cable first.** A poor mini-HDMI cable or adapter drops the picture or the sound now
  and then, on any board, which looks like a fault in the signal.
* **No signal after power-up, until the reset button is pressed**, on the PiZero boards: a display
  that's on feeds the unpowered board through the HDMI cable, holding 3V3 near 1.3 V, and the chip
  then starts in BOOTSEL, before any firmware runs. A Pico's regulator keeps 3V3 near 0 V.
* The signal only lasts while `device.py` runs, as a run ends with a rescue reset. So test with runs
  of 10 to 30 s (`--frames 600` to `1800`).
* **When the HSTX shows nothing**, run pico_hdmi's example on the same board, then compare its
  command lists in RAM with ours. That found islands with one guard pixel instead of two at each
  end, which no display accepted.
* Live registers (PIO, HSTX, pads, IO_BANK0, PWM, DMA) can be read while the firmware runs. Connect
  a second client to the running probe's Tcl port ([device.md](device.md#several-probes)), from a
  wrapper around `device.py`.


## Ideas

* **Borders sent by the DMA**, from a black word read without incrementing, as black scanlines are.
  This would save about 1 KiB of line buffers on the RP2350, and a fifth of the DMA's line buffer
  reads in Pixel perfect, at the cost of two more blocks in each line's list.
* **A test ROM for core 1's worst line:** the emphasis toggled on every scanline, so that each line
  rebuilds all 32 colors (and on the RP2350 their dimmed copies), with the menu's text over it, run
  with dimmed scanlines. Games only hint at the margin, and `output_late_lines()` shows a missed
  deadline, not how close one came.


## References

* [PicoDVI](https://github.com/Wren6991/PicoDVI) (`software/libdvi/`): the PIO and DMA approach.
* [pico_hdmi](https://github.com/fliperama86/pico_hdmi) (HSTX only): `src/hstx_packet.c` has the
  packets, BCH codes, clock regeneration, InfoFrames and IEC 60958 channel status. See also its
  `docs/hdmi.md` and `docs/Sync_Compatibility_Analysis.md`.
* [pico-infonesPlus](https://github.com/PicoPlus-devel/pico-infonesPlus): `pico_lib/dvi/` has data
  islands and audio over PIO, with settings for the RP2350-PiZero (`HW_CONFIG` 7).
