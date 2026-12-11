# Audio output

How each frontend plays the APU's samples: the PC through SDL, and the board over HDMI, I2S or PWM.
The core's side is in [apu.md](apu.md#draining), and what fast-forward and half speed do to the
sound in [fast_forward.md](fast_forward.md#sound).


## PC

The timer, or the display's variable refresh rate, paces the frames, and the audio follows
(`src/platform/pc/sdl/audio.cpp`). The stream's rate is nudged by up to 0.25%, in proportion to the
queue's distance from its target: 25 ms, or 50 ms at half speed. That alone holds the queue near the
target. When the queue runs dry, or exceeds the target by 10 ms, it restarts at the target.

The speed is read at each drain. Half speed plays an octave lower, with twice the cycles per sample,
and 2x to 4x are time-stretched. Uncapped and muted play still drain the APU, but queue nothing.

`mite_headless --wav` writes the samples (48 kHz, mono, 16 bits), time-stretched as fast-forward
plays them when given `--speed N`.


## The board's queue

Core 0 hands the samples to core 1 through a queue (`audio_queue.hpp`). Core 1's line interrupt
empties the queue into the output playing, and applies its volume setting.

* **Filling.** Every 8 NES lines, core 0 takes the samples that the APU has mixed so far
  (`emu_mixed_audio_samples()`), up to 200 at a time, and it takes the rest at the end of a frame.
  Bringing the APU up to date for smaller batches would cost more. At half speed the batches would
  double, so core 0 renders up to the current time instead, as it does once a light gun has fired.
* **Level.** Core 0 nudges the emulator's audio rate to keep the queue at its target. The target
  covers a batch, plus how far the emulator runs ahead of the output. LCD frames run a little long
  or short to follow the panel ([lcd_output.md](lcd_output.md)), and the rate follows them before
  the nudge.
* **Running dry.** The output holds its last sample until the queue is back at its target.
  `device.py` reports how many times that happened (`audio_underruns()`).
* **Stopping.** When the sound stops for a while (the menu opens, and Home after it), core 0 queues
  a fade to silence of a few milliseconds, then enough silence to restart a dry output
  (`audio_queue_fade_out()`). Otherwise the output would hold the game's last sample, and a later
  jump to silence would click. PWM would also whine while holding it (see [PWM](#pwm)).
* **Always on.** The output plays from startup, silence in Home, and through a change of resolution,
  so that a DAC keeps its clocks, a codec its setup, and PWM its level.


## I2S and PWM

I2S and PWM are the audio outputs besides HDMI. Composite video and the LCD need one of them. HDMI
video can also use one, on a board with GPIOs to spare, and the HDMI cable then carries no sound.

* **I2S** sends the samples to a DAC board, which gives a line-level signal.
* **PWM** needs no DAC. Two pins carry fast pulses, and a filter turns them into a signal for
  headphones.

The Audio Out setting picks one at run time, among those the build offers: HDMI with HDMI video, and
I2S and PWM where the board file gives their pins (on the Feathers, with composite video only). Core
0 switches between frames (`audio_output.cpp`), and HDMI keeps sending its data islands, without the
audio.

Only the output playing drives its pins, so both circuits may be wired at once, even on shared pins
(GP0-1 on a Pico). While PWM plays, the I2S data pin is held low, so the DAC outputs silence. The
setup pages have the wiring ([I2S](../setup/i2s_audio.md), [PWM](../setup/pwm_audio.md)). Both are
mono, with the same samples on left and right.

The video output's line interrupt, on core 1, moves samples from the queue to the output, at most
about 64 µs apart. The rate is 800 samples per video frame: 48,000 Hz with HDMI video, and about
48,079 Hz with composite.

### I2S

The PIO generates the clocks and sends the samples, and its fractional divider sets the rate. Its
clock edges are slightly uneven, which the DAC's PLL tolerates.

The interrupt tops up the PIO's FIFO of 8 samples, so the PIO alone sets the pace. The FIFO lasts
over 2 composite lines, so an interrupt can be a line late. The DAC needs its clocks even with no
sound, which is why the last sample repeats while the queue is dry.

#### The TLV320DAC3100 codec

The headphone jack and speaker of the Fruit Jam, and of the Adafruit I2S board that pico-bootLoader
wires to the Feather, are on a TLV320DAC3100: a DAC with amplifiers, silent until it's set up over
I2C (`tlv320.inc`). Untested, as no such board was at hand. It stays in reset unless I2S plays, and
each switch to I2S sets it up again. It has no clock of its own, so its PLL makes one from the bit
clock, and keeps pace with our rate. Its I2C shares the HDMI port's DDC lines, the same bus.

* **Levels.** Its digital volume stays at 0 dB, so loud samples don't clip; the gain is in its
  amplifiers. The headphones match what infonesPlus plays at its default volume, where most of the
  gain is digital. The speaker is 6 dB quieter, near the volume cap of Adafruit's Fruit Jam library:
  at the level of infonesPlus, its amplifier would clip loud parts even at our default Volume.
* **Headphones.** Plugging them in mutes the speaker. Core 0 reads the codec's headset detection a
  few times a second, between frames.
* **No answer.** If the codec doesn't answer, Home or a toast says so, and the setting switches to
  HDMI. With composite video, I2S plays on, silent, so that the queue drains as usual.

### PWM

One PWM slice drives both pins, at 3 periods per sample: about 144 kHz, well above the audio. A
faster carrier gains little, because each period then has fewer levels. Each period's rounding error
is carried into the next, which pushes that noise above the audible range. A slice has no FIFO, so
the interrupt fills a ring of 30 levels, which the DMA sends one per period. Where the pins aren't
one slice's pair, as on the Olimex PICO-PC's jack, two slices run in step, each with its DMA reading
the same ring.

What the output needs to stay quiet:

* **A ramp at start and stop.** The 47 µF filter capacitor blocks DC from the output. It charges to
  the supply's midpoint through the headphones, which hear any sudden change in that current. So the
  level ramps up from low, where the pins start, to the midpoint, one step per video line, and back
  down before another output takes over and the pins are released. Steps a few times slower would
  fall in the audible range, and whine.
* **Silence on a whole or half step.** A level held a fraction off a whole step whines too: the
  carried rounding then adds a step at a steady rate, often an audible one. On a whole or half step,
  the rounding repeats too fast to hear.
* **Opposed pulses.** Pulses on the right pin end where those on the left begin. Near silence, one
  output is then always high, so the current drawn from the buffer's supply stays level, rather than
  switching at the carrier and reaching the shared ground.
* **Pins connected once the PWM runs.** Until a slice has counted, its outputs stay low, which the
  inversion turns high on the right pin: connected before, it popped.

Powering the board on or off still makes noise, which only a mute circuit on the output would hide.
The capacitor charges as the buffer's supply comes up, before the firmware runs, and drains as it
goes down.


## References

* Adafruit's UDA1334A guide: <https://learn.adafruit.com/adafruit-i2s-stereo-decoder-uda1334a>.
* TI's TLV320DAC3100 datasheet: <https://www.ti.com/lit/ds/symlink/tlv320dac3100.pdf>.
