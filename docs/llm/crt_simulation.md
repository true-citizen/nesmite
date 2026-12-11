# CRT simulation

When its window is at least 1080 pixels tall (Ctrl+5 or more, or F11 on a 1080p screen), `mite`
shows the game as a NES would look over composite video on a CRT: color bleed, dots at color edges,
dither that blends, rainbows, scanlines and the beam. All of it comes from the signal rather than
being painted on. The menus and Home go through it too. In a smaller window, the picture stays
sharp.

It simulates a NES, not the board's composite output ([composite_output.md](composite_output.md)).


## Settings

The CRT picture and the sharp picture have separate settings, and the menus list those of the
picture shown: `CRT type` and `CRT colors` for the CRT, `Color palette` and `Scaling mode` for the
sharp picture.

The types are named by kind, not after TV models. Their figures come from a few chips' datasheets
and from [Lola Retro](https://github.com/zoran123456/lola-retro)'s `consumer-tv-composite` and
`studio-monitor-composite` presets.

| CRT type | Decoder | Tube |
| --- | --- | --- |
| Consumer TV | A notch filter (`philips` in the model) | A spot that grows a lot with brightness, and a coarse mask |
| Comb filter TV | A line delay cut for 227.5 cycles, on the color band only (`comb`) | The same |
| PVM style | The same comb (`pvm`) | A spot that varies less with brightness, and a finer mask |

Red push, under `CRT colors`, works with all three. It's Sony's color matrix, on a set with a bluer
white. On the two TVs it also adds some peaking, a sharpening (`sony`, `comb_red`). The monitor gets
the matrix alone (`pvm_red`), as monitors don't sharpen.

The console's timing is fixed, and isn't part of a preset. The figures are in
`src/platform/pc/sdl/crt_figures.hpp`, shared with the reference model
(`tools/composite/crt_model.hpp`) so that the two can't drift apart. Each keeps its own code, so
comparing them remains a real check.


## How it works

The CPU makes the signal and decodes it, and the GPU draws the tube.

**`CrtDecoder`** builds what a NES would send, straight from each line's colors, and runs the
model's filters on it.

* It works at a sample per half clock, 12 per subcarrier cycle, which fits the PPU's wave exactly.
* Each palette row's color comes slightly later than the last (the PPU differential phase), made by
  mixing in a share of the half clock before.
* The filters are causal, so several lines run side by side with GCC's vector extensions: 8 with
  AVX2, which the PC build enables, and 4 without.
* It needs no sync or burst to find: a line's phase is `4 * (line + frame) mod 12`.

**`CrtTube`** runs two shaders through SDL's GPU renderer:

* `crt_beam.frag` works along each line. Every point spreads its light over a spot whose width grows
  with its brightness, which blends a bright dither and leaves a dark one sharp.
* `crt_face.frag` works per screen pixel. It adds up the 3 nearest lines. A spot is a Gaussian, so a
  line's light over a pixel comes from its integral, without supersampling. Then come the mask, the
  phosphors, and sRGB.

Averaging happens in linear light throughout. `scripts/build_shaders.sh` compiles the shaders into
`src/platform/pc/sdl/crt_shaders.hpp`, so that builds need no shader tools.


## Design decisions

* **Not all on the GPU.** Short one-sided filters would work there: with 36 and 60 taps, they come
  within a ΔE of 0.13 of the analog ones. But they would duplicate the decoder in a shader, and
  tests would then need a GPU. A symmetric filter of the same strength misses by a ΔE of 1.75, as
  the lag and the ringing shape the fringes.
* **Not all on the CPU.** At 1440p, the tube alone took over half a frame on four cores of a fast
  desktop CPU, where a GPU takes under a millisecond.
* **8 points per dot.** With 4, one-pixel stripes lost 8% of their strength, as the square wave's
  fast edges alias. The model and the live picture then agreed on the wrong answer.
* **Lags** come from the filters as they run (`filter_lag()`). Analog formulas, or lags rounded to a
  sample, shift brightness against color by an amount that depends on the sample rate.
* **Denormals.** Over flat colors, filters decay into denormal numbers, which are 10 times slower.
  So the wave carries a millionth of a volt of subcarrier, which keeps the filters out of them, and
  which a comb adds up rather than cancels.
* **Frame phases.** A NES alternates two phases, whose dots and fringes the eye averages. Both are
  decoded for each frame shown, and their light is averaged, so the picture stays still, as with
  Lola Retro's `No flicker`. That only halves those patterns, as the phases are 2/3 of a cycle
  apart. One phase per frame would make them shimmer at 30 Hz, and flicker on a display that isn't
  at a multiple of 60 Hz. Battletoads' 3 phases are averaged, which cancels its crawl.
* **Menus and Home** go into the signal, as on the board's composite output. So they look like
  what's around them, and the window keeps its shape when a game closes. The overlay glyphs replace
  dots in the decoder's own copy of a line, never in the frame buffer, and its dimming scales the
  game's wave above blanking. These colors have no NES wave, so `rgb_wave()` makes one: a sine that
  a standard matrix reads back as just that color, with full scale at a NES's `$20`. Red push acts
  on it as on a game. Small text gets soft, with slight fringes, but stays readable on all presets.
* **Brightness.** The screen shows 0.75 of the tube's light, on all presets and screen sizes, so
  that they look alike. Nothing compensates for the scanlines: a spot keeps its light, so before the
  0.75, white averages 1, and peaks at 1.04 to 1.12. The headroom is for the mask's bright stripes,
  and it limits their strength.
  * Stripes twice as strong as the TVs' took 0.67 of the light, which looked too dim.
  * Limiting bright stripes instead washed out colors, as red, green and blue were each limited
    alone (a ΔE of 10 on pale colors), and left bands of color where stripes beat with pixels.
  * Stripes finer than 3 screen pixels are left out, as they would beat against the pixels. Up to
    4K, that's all of the monitor's.
* **Color.** Decoded by the burst alone, a NES shows less color than other palettes give it. So the
  presets turn the TV Color knob up to 1.2, where flat colors come nearest to FBX's Composite Direct
  and PVM Style palettes. 1.32, which undoes the burst's scaling, overshoots them.
* **The red push white.** The matrix belongs on a set with a bluer white than the standard one,
  which turns the red gun down. On a neutral white, it pushed reds too far. The white is 9300K + 27
  MPCD (x 0.281, y 0.311), from others' research, as no measurement of a Sony set's was found. The
  picture is shown as an eye adapted to that white sees it (Bradford), as it would look blue on a
  screen otherwise. Only the face shader's color matrix differs, at no cost.
* **A PC that can't keep up.** SDL's present waits for the GPU, so the game slows down with it, and
  the sound may crackle. That's accepted. Frames that come faster than the display's (fast-forward)
  skip the CRT's work altogether. The CRT never touches the frame buffer, so emulation runs the
  same.


## Validation

`scripts/test_crt.sh` compares the live picture with the model, on all NES colors and on game frames
(the scenes shared with `compare_composite.sh`).

1. **Checks first**, as for `compare_composite.sh`
   ([composite_output.md](composite_output.md#evidence)): lines must sit at the phases given, edges
   must fall in the same place, one-pixel stripes must have the strength that datasheets give, and a
   white line's light must stay on its own line.
2. **Scores.** It then scores ΔE per dot after the beam, for the decoder and for the tube's own
   picture, read back from the GPU. All must stay under 0.5, where two NES revisions are about 2
   apart.
3. **The UI.** Its colors must read back as themselves, and the overlay's glyphs and dimming must
   land where they're asked to.
4. **The mask**, on its own: it must leave colors alone, show no bands on white, keep white as
   bright as without it, and keep its stripes.

The test also prints the decoder's time per frame.

All this only shows that the two decoders agree, not that they match a real CRT: no calibrated
capture of a NES on one was found. So the test also prints how far the colors are from other
palettes' (FBX, Mesen, Sony CXA, NESdev's 2C02G), in lightness and colorfulness. That's no pass or
fail limit, because those palettes disagree with each other. And the Color knob sets the
colorfulness here, so it isn't an independent check of that. The comparison undoes the screen's
0.75, and scales color by the NES burst, as a TV's automatic control does.


## Limits

* **Vulkan only.** Only SPIR-V shaders are built. Elsewhere, the picture stays sharp. Windows' D3D12
  needs DXIL, and macOS needs MSL, from the same sources (`SDL_shadercross`, or `dxc` and
  `SPIRV-Cross`).
* **GPU cost.** On a fast desktop GPU, the present takes under 2 ms. Integrated GPUs weren't tried.
* **The window can't be dragged to a size.** Use Ctrl+1 to Ctrl+9, as far as they fit, and F11.
* **A faint wave stays in flat colors** on the monitor, whose narrow spot leaves some of the PPU's
  10.7 MHz harmonic (under 1 of 255). On the TVs, the stripes are the strongest pattern, at 4 pixels
  apart.


## Ideas

* A mask snapped to whole screen pixels, for pictures that are too small for real stripes.
* A tube's faded edges and curve, and phosphors' glow and trails.


## References

* [Lola Retro](https://github.com/zoran123456/lola-retro) (MIT), a CRT shader with sourced figures
  for TVs, tubes and consoles, in its `docs/sources/`. From it come the spot sizes, the mask
  pitches, the tube gamma and phosphors, and the red push, as read from Sony's datasheet.
* ["Correct" Color: Some Evidence Related to the NES](https://forums.libretro.com/t/correct-color-some-evidence-related-to-the-nes/48914/149),
  on the libretro forum: real sets' demodulators, and the white they were likely paired with.
