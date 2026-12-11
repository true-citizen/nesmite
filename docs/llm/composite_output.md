# Composite output

Composite video is for boards without an HDMI port, such as the Raspberry Pi Pico, and for CRTs and
scalers that take a NES's own signal. Five GPIOs drive a resistor ladder
([setup/composite_video.md](../setup/composite_video.md) has the wiring), which sends an NTSC signal
into the display's composite input. The samples are timed like a NES's, so the picture has its
colors and artifacts.

The code is `src/platform/pico/video/composite.cpp` and `composite.pio`.
`src/platform/mcu/video/composite_signal.hpp` holds the levels and the colors, separate from the
hardware code, so that a PC can check them. Composite shares the frame buffer and its pacing with
HDMI ([firmware.md](firmware.md#two-cores-one-frame-buffer), [fast_forward.md](fast_forward.md)).
The sound goes through I2S or PWM ([audio_output.md](audio_output.md)).


## How composite carries a picture

A composite signal is one voltage on one wire, line by line. Its level is the brightness. The color
rides on top as a wave at 3.58 MHz, the subcarrier: where the wave's peaks fall gives the hue, and
its size gives the saturation. Each line starts with a sync, a dip below black that marks a line
(or, when longer, a frame), then a short burst of the wave. The display locks onto the burst to know
where the peaks should fall.

The display tells color from brightness by frequency. So fine detail near 3.58 MHz shows as false
color, and colors bleed at edges. That's part of the NES's look.

The NES makes its color wave as a square wave between two levels, set by the color's palette row
(its brightness), and shifted by its hue to one of 12 phases. A display only sees that wave's mean
and its fundamental: the sine at 3.58 MHz within it.

Two units come up below. ΔE (CIE76) is the distance between two colors as the eye roughly judges it:
2 to 3 is barely visible side by side, and 10 is obvious. IRE is the unit of TV levels, 1/140 of the
signal's 1 V span, about 7 mV.


## Signal

NTSC, 240p: 262 lines, not interlaced, at 60.0988 Hz. That's the NES's true rate, whereas HDMI runs
at 60.00 Hz.

### Timing

The sample rate is 6 times the subcarrier, 21.477 MHz, which is the NES's master clock. So a NES
pixel is 4 samples, which fill one 32-bit word, and a line is 1364 samples (341 words), as on the
NES.

A subcarrier cycle is 6 samples, or 88 system clock cycles at 315 MHz. So the PIO loop takes 14, 15
and 15 cycles per sample, with no clock divider. Every flat color then repeats once per subcarrier
cycle, and its timing errors all fall on harmonics of the subcarrier, which the display reads as a
slightly different color rather than as noise.

One DMA word per NES pixel is 5.4 million words per second, against 37.8 million for HDMI's three
lanes.

### Levels

The levels are the NES's, as measured into 75 Ω (NESdev): blanking and black at 0.312 V, sync at
0.048 V and white at 1.10 V. The ladder reaches 1.19 V. Every level falls within 19 mV of one of the
ladder codes, which is about the measurement's own error (±2 IRE, 14 mV). Blanking and black use the
code at 0.313 V, flat rather than dithered, which gives truer colors. Sync uses the code at 0.033 V.

The codes aren't evenly spaced. The resistors aren't exact binary weights, each pin adds about 35 Ω
to its resistor, and the pins that are low pull the output down through theirs. So `dac_table()`
computes each code's voltage at compile time from the resistors, `MITE_COMPOSITE_RESISTORS` in the
board file:

```
G[i] = 1 / (R[i] + 35)    V(code) = 3.3 * sum(G[i] of set bits) / (sum(G) + 1/75)
```

### Colors

A color becomes the 6 samples of one subcarrier cycle:

```
s[k] = Y + U sin(60° k + 90°) + V cos(60° k + 90°), to volts, to the nearest code
```

Each sample's rounding error is carried into the next. The error is carried around the cycle twice,
and the samples of the second lap are kept, so the first sample also gets the last one's error, and
the pattern repeats cleanly.

The default palette, NES Signal, takes Y, U and V from the PPU's own wave. `nes_color_signal()`
computes the wave's mean and fundamental from the measured levels, over the 12 half clocks of a
cycle (`ppu_wave()`), with emphasis attenuating part of them. Without emphasis, a table entry per
hue times the row's swing gives the same result faster. Each palette row's chroma also turns 3.75°
later than the last. That's the PPU differential phase, between 2.5° on the 2C02E and 5° on the
2C02G.

The other palettes and the UI's colors come from RGB, in `color_signal()`:

```
Y = 0.299 R + 0.587 G + 0.114 B    U = 0.492 (B - Y)    V = 0.877 (R - Y), times the chroma gain
```

### Burst

The burst is the NES's: a square wave at -U, between 0.148 and 0.524 V, on two codes. Its
fundamental is about 0.5 V peak to peak, against the standard's 0.29 V. Displays scale chroma by the
burst, so the chroma gain above raises the RGB colors' chroma to match. A sine on these few codes
was 4° off.

### Slots

Sample k spans half clocks 2k and 2k + 1 of the PPU color generator, so the burst rises on a pixel
edge, as in NESdev's generator. A pixel is 4 samples and a cycle is 6, so a pixel starts at sample
0, 4 or 2 of the cycle, by `(line_slot + x) % 3`. A color is then three words, one per slot, and
encoding a line is a loop over 3 pixels with the 3 slots' tables.

341 words per line is 2 more than a multiple of 3, so the slot advances by 2 on each line, as on a
NES: the color phase shifts by 120° per line, and repeats every 3 lines. An odd frame's last line is
a word short where the game skips a dot (see [Design decisions](#design-decisions)).

### Lines

A line, in dots (words):

| Front porch | Sync | Breezeway | Burst | Back porch | Left border | Active | Right border |
| ----------- | ---- | --------- | ----- | ---------- | ----------- | ------ | ------------ |
| 9           | 25   | 4         | 15    | 6          | 15          | 256    | 11           |

The borders are black. The picture is on rows 0-239. Rows 240-244 are blank, 245-247 carry the
vertical sync (sync for 318 dots from the line's sync start), and 248-261 are blank.

### DMA

The DMA works as for HDMI: one data channel, chained to a control channel that walks a list of
blocks. Long constant parts are read from one word, without incrementing. Line buffers alternate by
NES line parity, and hold the active part only.

The IRQ fires as a line's active part ends, or on a vertical sync line as its long sync ends. It
picks the list for the next line, and points its burst block at one of 3 burst buffers, by slot. It
must do so while the line's last block is sent. Lists start at the sync, so that block is the 20
words of border and porch after the picture, or the 23 after a long sync. Ending lists on the active
part, as HDMI's do, would leave a vertical sync line only 3 words after its sync.


## The deadline

A line is encoded between the end of the active part two lines earlier, the last line with the same
parity, and its own active part: about 25,000 cycles, against HDMI's 16,000. The pixel loop is a
small part of that, about 2,000 cycles a line on the RP2040. Core 1's time hasn't been measured, but
no line was late, menus included.

The limit is a full rebuild of a line's colors, which menu dimming asks for on some rows. Summing
the 12 half clocks for every color gave the Pico 5 late lines with a menu, hence the shortcut
without emphasis. With emphasis, the full sum is fast enough for two rebuilds per frame under a
menu.

Core 1's code and tables, with the sync and blanking words, are in scratch X, as for HDMI
([firmware.md](firmware.md#ram)). Composite builds leave out HDMI's line buffers and tables.

At 315 MHz, the RP2040's flash runs at a quarter of the system clock, rather than at half as with
HDMI: half would be too fast, and the divider must be even. Nearly all ROM reads still hit the
cache. The RP2350's flash runs at a third.

With heavy overclocking (262 extra lines), the Pico's sound may run dry a few times early on, as the
RP2040-PiZero's does over HDMI.


## Design decisions

* **Clock: 315 MHz** for every composite build, which gives exactly 88 cycles per subcarrier cycle
  (VCO 1260 MHz, post dividers 2 and 2, so `set_sys_clock_khz()` reaches it). The other exact clocks
  from the 12 MHz crystal (252, 262.5 and 283.5 MHz) all need loops over several subcarrier cycles,
  which add faint unwanted patterns (spurs) of about 0.6 IRE to the picture. 1.20 V is enough on all
  three core types, though composite builds allow up to 1.30 V.
* **A crystal.** The subcarrier is the system clock divided by 88, and displays only lock to it
  within about 100 ppm, which the tested boards meet. A ceramic resonator can be 2000 ppm off, and
  the picture then shows in black and white. The GroundStudio Marble Pico has one, so it isn't
  supported. To check a board, compare the chip's timer (`TIMER` at `0x40054028` on the RP2040,
  `0x400b0028` on the RP2350) with the PC's clock over SWD for a few minutes.
* **DAC: 5 GPIOs**, with a resistor each, driven by the PIO. One pin, with PWM
  ([rp2040_pwm_ntsc_textgraph2](https://github.com/KenKenMkIISR/rp2040_pwm_ntsc_textgraph2)) or a
  PIO bitstream, gives clearly tinted colors (a mean ΔE of 10-16, against 2.5 here) and 3-5 times
  the out-of-band ripple, and depends on the pins' edges. A 4-bit ladder scored 4-6. A sixth pin
  gains little, and the PIO needs its pins consecutive.
* **Colors: NES Signal by default.** An RGB palette can't match a NES: it has been decoded once and
  clipped to RGB, and its emphasis only approximates the real attenuation. The other palettes,
  Home's colors and the overlay stay on the RGB path, and dimming scales the signal.
  `set_line_nes_color()` is the one place that chooses between them. Where an RGB color is needed,
  as for the output hash, the Composite Direct palette stands in for NES Signal.
* **The fundamental, not the wave.** Averaging the PPU's square wave down to 6 samples loses 13% of
  the saturation on the odd hues, whose edges fall inside a sample. A sine with the right
  fundamental doesn't, and what's left above the subcarrier is out of a display's band. 12 samples
  per cycle would double the DMA's work for nothing visible: with an ideal DAC, 6 are within a mean
  ΔE of 0.6.
* **The NES's burst.** A standard burst, with the chroma scaled down to match, decodes flat colors
  the same. But it turns up the display's chroma gain, and with it the color fringes that bright
  edges leak into chroma: a mean ΔE of 3.3 rather than 1.0 on game frames.
* **Black borders.** A NES fills them with the backdrop color (by NESdev's timing tables), but some
  Famiclones leave them black, which looks better. Inside the picture, the difference only shows on
  the outermost pixel or two against a bright backdrop.
* **PIO order.** 14, 15 and 15 cycles, rather than 15, 15 and 14, puts the burst's edges where the
  samples' uneven lengths average out, in line with the colors.
* **The skipped dot follows the game.** A NES skips a dot on odd frames, but only with rendering on
  at the end of the pre-render line. Battletoads blanks there during play, so its color pattern
  repeats every 3 frames rather than 2, and visibly crawls. The output keeps its own frame parity,
  as its frames don't match the game's one to one at other speeds. Only the choice between the 2-
  and the 3-frame pattern follows the game (`emu_odd_frames_skip_dot()`).
* **The NES's own line length.** A NES line is 227⅓ subcarrier cycles, so the false color at edges
  shifts on each line, and moves between frames. Other lengths trade one artifact for another, as a
  frame holds about as much false color whatever the timing: a pattern that moves flickers when
  scrolling, and one that stands still distorts static pixels. 227.5 and 228 cycles per line
  scrolled far more steadily but hurt static detail. 227.5 with the phase flipped every frame was
  sharp on static shots, and flickered as the NES's does when scrolling. Flipping only the rows
  whose scroll hadn't changed came closest, but distorted sprites over per-line scrolling.
* **The Pico's regulator.** Its 3.3 V regulator is a switching one, and its default power-save mode
  added noise to the ladder's reference under some conditions. At startup, the firmware drives GP23
  (`PICO_SMPS_MODE_PIN`) high to take it out of that mode, except on the W boards, where that GPIO
  powers the wireless chip instead.
* **No capacitor, default slew.** The scope shows no noise or ringing to remove. 100-220 pF from the
  RCA center to GND would round the DAC's steps, with a cutoff of about 15-33 MHz against the ladder
  and the load. The pins drive at 12 mA, as other strengths change the 35 Ω that `dac_table()`
  assumes.
* **NESmite's own TV model**, for the tests below. None of the open-source decoders takes this
  signal as it is: they fix their samples per cycle and their line length, start from RGB, or need a
  GPU. Adapting one would have replaced most of it. Lola Retro's notes were the best source of
  figures.
* **No scaling or scanline modes.** The menus of composite builds hide those settings, and leave
  their values in the settings file alone.


## Evidence

Two PC tools check the signal against models, as no capture of a NES on a CRT was found to compare
with.

### Flat colors

`scripts/test_composite.sh` runs `composite.cpp` against a fake DMA (`tools/composite/`). It takes
one subcarrier cycle of each flat color at the system clock's resolution, and decodes it as a
display would, from its mean (brightness) and its fundamental (color, relative to the burst and
scaled by it). It then compares the decoded color with a reference, by ΔE, for all 8 emphasis
settings: NES colors with a model of the PPU wave from NESdev's levels, and RGB ones with the
palette (FBX Composite Direct). A perfect signal scores 0.

With random resistors of 5% tolerance, flat colors average a ΔE of about 2.3 (4.2 on the worst
simulated board), and with 1%, about 1.3.

### Whole frames

`scripts/compare_composite.sh` covers what flat colors don't: edges, dither and dot crawl. It builds
the samples of `composite.cpp` and of a modeled NES, from the PPU's own wave on one time base. It
sends both through a software TV and tube (`tools/composite/crt_model.hpp`), a pair of frames at a
time, from raw frames of real games (`mite_headless --capture-colors`), and writes pictures of both,
side by side, to `../mite_build_composite/`.

The TV finds the syncs, black and the burst in the samples, so it takes any console's timing. Its
figures, and where they come from, are in `src/platform/pc/sdl/crt_figures.hpp`, shared with the
PC's CRT picture ([crt_simulation.md](crt_simulation.md)). It has three presets:

* `philips`: a notch filter, without peaking (a sharpening)
* `sony`: red push and some peaking
* `comb`: a fixed line delay cut for 227.5 cycles, which a NES's line misses by a quarter of a dot.
  Brightness is the signal minus the combed color, so that a thin line stays on its line.

No measured response of a whole TV was found, so the presets show a range rather than a given set.
Trust what holds across them, not absolute colors.

A score means nothing on misaligned frames, so checks come first: flat colors must match
`test_composite.sh`'s, edges must fall on pixels' edges in both signals, both must agree on each
line's sync and burst, and one-pixel stripes must keep the strength that datasheets give. The
patterns that games use come out unprompted: a NES's false color moves in a 3-line pattern, Genesis
H40 stripes (exactly 228 cycles per line) make a rainbow that stands still, and a checkerboard flips
its color by line, for the beam and the eye to cancel.

Scores compare the light the beam leaves at each dot and line, not the signal itself. The signal
would also count the PPU's third harmonic, which gets past the notch filter but which the beam
smooths away. Each score is a mean over game frames, taking a pair of frames as the eye adds them
up. The model's delays are exact and its spot sits on the middle of each line, or the scores would
follow a sample rate's rounding errors.

What the scores show, on every preset:

* The output sits closer to a modeled NES than two NES revisions (2C02E and 2C02G) do to each other.
* Against the RGB path with a standard burst, NES Signal halves the distance, and the NES's burst
  cuts what's left by about three.
* A sixth pin, or even an ideal DAC, would gain little over the five.


## Lessons

* **Scope checks need a load.** Load the output with the display or about 75 Ω (100 Ω and 330 Ω in
  parallel), as levels read far too high without one. Use DC coupling, 200 mV/div and 10 µs/div, and
  trigger on the falling edge at about 0.15 V. Expect a line every 63.5 µs: a 4.7 µs dip to 0.03 V,
  blanking at 0.31 V, then a burst of about 0.15-0.52 V. Check the scope's offset first.
* **What looks like ringing around blanking is the burst.**
* **Grays came out tinted**, as their carried errors could repeat with the cycle. They now use only
  patterns that repeat faster (`cycle_words()`), which displays can't read as color. Near-gray
  colors look right without that.
* **The menus' 6-pixel text** is soft, with color fringes, as on a real NES, and stays readable.
* **Test on a TV and on a scaler.** If they disagree, trust the TV on whether the signal is valid,
  and treat the scaler as the harder test.
* **NES Signal looks more fringed than the RGB path**, on sprites in SMB and backgrounds in Contra.
  That's expected: chroma keeps its real size, so more of it leaks into brightness at edges. A
  Famiclone shows similar fringing.
* **`--verify` doesn't exercise NES Signal.** The output hash covers the colors, so `--verify` uses
  the `mite_headless` palette, not the build's default. A plain `run` shows NES Signal.


## Ideas

* Measured values of the five resistors in the level table, to remove their tolerance.
* Component video, and maybe VGA, on the same split of the outputs. Not S-Video, for lack of a
  connector.
* If rebuilding colors ever gets too slow, keep the 6 samples of the 64 NES colors per palette, and
  reach emphasis and dimming by a cheaper route.


## References

* NESdev: <https://www.nesdev.org/wiki/NTSC_video> (levels, timing, phases).
* [rp2040-ntsc-tv](https://github.com/xrip/rp2040-ntsc-tv): composite and VGA, at 315 MHz on the
  RP2040 and RP2350.
* [ntsc-cvbs-pico](https://github.com/artyomsoft/ntsc-cvbs-pico) and
  [pico-composite8](https://github.com/obstruse/pico-composite8): PIO and resistor ladders.
* Philips TDA8360/61/62 (filters, delay line, peaking):
  <https://radiobooka.ru/manuals/tda/TDA8360,_TDA8361,_TDA8362.pdf>.
* [Lola Retro](https://github.com/zoran123456/lola-retro), a CRT shader with figures for TVs, tubes
  and consoles, and their sources in its `docs/sources/`.
