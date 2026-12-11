# APU

How the APU works, both its timing and its sound, and the rules to keep when changing it. The code
is `src/emu/apu.cpp`.


## Overview

Nothing in the APU runs per CPU cycle. Its state holds the absolute times, in CPU cycles, of what
happens next, and it only does work:

* at deadlines: frame counter steps, delayed register effects, and the DMC byte boundaries that
  request a DMA
* on register reads and writes
* when the frontend drains the audio

The sound is synthesized lazily. A channel steps its timer only when something is about to change
its settings, and it records the changes of its output level, not samples. So the cost depends on
the number of output samples and level changes, never on CPU cycles, and silent or steady channels
cost nothing.

Synthesis never affects timing, because it touches nothing that the timing reads. The sections below
describe them separately.


## Timing

### Deadlines

The APU deadline is part of the core's events ([architecture.md](architecture.md#events)):
`update_deadline()` calls `emu_update_next_event_time()`, and `apu_handle_deadline()` runs when
`cpu_time` reaches it. What follows from that:

* Register accesses see the exact `cpu_time`, but nothing may rely on running every cycle.
* An event at cycle T runs before T's memory access. In DMA cycles it runs after. So APU code
  reached from a DMA access (`apu_dmc_set_read_buffer()`) works at `cpu_time - 1`.
* Halted reads repeat on idle DMA cycles, so `apu_mem_read()` can also run in the middle of a DMA.
* Lazy state must be brought up to date regularly, so that its times stay within 2^31 cycles of
  `cpu_time`. The DMC's is, on every deadline.
* While overclocking pauses the APU, `apu_pause()` has delayed all its times, and accesses take
  effect when it resumes. So read the time with `emu_device_time()`
  ([architecture.md](architecture.md#overclocking)).

### State

The `Apu` struct is the whole saved state: the register values (decoded where used), counters and
absolute timestamps. A `pending` bitmask says which of the optional timestamps are set: the `$4017`
apply (a `$4017` write takes effect a few cycles later), the IRQ flag clear, the DMC start and
disable delays, and delayed length counter writes. `earliest_deadline()` derives `apu_deadline` from
them.

* **Order.** At cycle T, `apu_handle_deadline()` handles the DMC's delays (which see the DMC as of
  T-1), the frame step, the `$4017` apply, the delayed length counter writes, then the DMC's bits up
  to T.
* **Frame clocks.** `frame_tick()` runs the quarter frame clock (envelopes, the linear counter) and
  the half frame clock (also the length counters and sweeps). There's no clock on the cycle after a
  clock.
* **Length counter and halt writes** apply at once, unless the APU has a deadline on the next cycle,
  which may be a frame clock. Then `APU_PENDING_LENGTH_WRITE` applies them in that handler, after
  the clock.
* **The DMC.** `dmc_advance(time)` runs its output bits up to and including `time`: the level, the
  shift register and, at byte boundaries, the buffer's reload and the DMA request. Only the
  boundaries that request a DMA are deadlines, and the other bits are caught up lazily. `$4011`
  writes set the level directly. A `$4010` write on a bit's cycle sets the period that bit reloads,
  as on a console.
* **Resets.** A hard reset starts the APU 8 cycles in the past, since the power-up reset sequence
  doesn't run as real cycles. A soft reset clears the APU IRQs, and keeps the triangle length
  counter, the frame counter mode and the DMC sample address and length. It restarts the triangle
  sequence at level 15.
* **Peeking.** `apu_mem_peek()` has no side effects.

### Save states

Only `Apu` is saved, as one block. It must stay free of padding, which the serializer checks. Saves
bring the DMC up to date first (`dmc_advance(cpu_time)`), so that equal states give equal bytes.

The synthesis state (timer phases, sequencer positions, the noise's shift register, the buffers)
isn't saved. A load and both resets call `resync()`, which restarts it at the power-on positions,
and primes the DC blocker so that the jump to the current levels isn't heard. A load can still
click.

A soft reset's jumps (the triangle to 15, the DMC to 0) thump on a console too. Its silenced
channels restart their phase, which can't be heard.


## Synthesis

### Recording changes

Two delta buffers, interleaved, hold the two mixer inputs: pulse (the squares) and TND (the
triangle, the noise and the DMC). For each output sample, an entry holds the change of that input's
average level over the sample's span.

A time maps to a sample position with one multiply (`sample_position()`, Q23: the top 9 bits are the
index, the rest the fraction). A level change `d` at position `k + f` adds `d * (1 - f)` to entry
`k` and `d * f` to entry `k + 1`. The mix pass sums the entries up, which gives the exact average
level over each sample: cheap anti-aliasing, without drift. Each channel records in time order, so
the running sums stay within the mixer's tables.

Levels are integers, in 1/32 steps of the mixer inputs, with NESdev's exact weights: square 32,
triangle 88, noise 59, and 32 per DMC step. The common approximation
`3 * triangle + 2 * noise + DMC` left a 5-9% residual in `apu_mixer/triangle.nes`.

### The catch-up rule

Each channel keeps its own timer state in `SynthChannel`: the next edge, the sequencer's position or
the shift register, and the output level. The square, triangle and noise timers exist only there.

Before anything changes the settings that a channel's output depends on (volume, period, duty,
gating, mute), `catch_up_channel()` steps the channel up to that time with the old settings.
Afterwards, `record_channel()` records the jump of its level, if any. So between those points the
settings are constant. Any new code that changes them must follow the rule, or the change lands at
the wrong time.

| Event | Catches up to | Channels |
| --- | --- | --- |
| `$4000`-`$400F` write | The write's cycle (an edge there uses the old settings) | That channel |
| `$4015` write | The write's cycle | All four |
| Frame clocks, `$4017` apply, delayed length writes | The cycle before (an edge on the clock's cycle uses the new settings) | All four |
| Soft reset | `cpu_time` | All four and the cart's sound (the DMC restarts) |
| Drain | `cpu_time - 1` | All four and the DMC |

The DMC records its level changes in `dmc_advance()`, at its bit times, and `$4011` writes record
the jump.

**The drain syncs to `cpu_time - 1`**, not `cpu_time`. It can run from `frontend_end_frame()` inside
`ppu_tick()`, before the cycle's deadline handler (in CPU cycles) or memory access (in DMA cycles).
Advancing the DMC to `cpu_time` there would run that cycle's bit too early, and change the timing.

### Channel loops

The loops go from level change to level change rather than from timer step to timer step, and are
shaped for in-order CPUs without branch prediction. They're tuned for the M33's registers, so
recount their instructions after touching them
([GUIDELINES.md](../../GUIDELINES.md#inspecting-generated-code)).

* **Square.** `DUTY_STEPS` gives the number of steps to the next change. A waveform period has two
  changes. It's muted while the period is below 8 or the sweep's target is above `$7FF`. `$4003` and
  `$4007` writes restart the sequence.
* **Triangle.** It records every step, because 30 of its 32 steps change the level. It freezes while
  the linear or the length counter is 0, as on hardware. At ultrasonic timer periods (below 2), it
  holds the midpoint, 7.5, instead of stepping.
* **Noise.** The next outputs are the shift register's next bits, so `countr_zero` finds the next
  change, up to `15 - tap` steps at once. Periods 4 and 8, with several changes per output sample,
  take a per-sample path instead, which sums a sample's changes with a popcount. It differs from
  recording each change only by rounding, by at most 1 LSB of output.
* **Steady channels** aren't stepped: squares and noise at volume 0 or muted, and the halted or
  ultrasonic triangle. `skip()` advances the timer phase with one division, and the sequence
  position where the sequence still moves (squares, the ultrasonic triangle). The `apu_mixer` tests
  rely on the phase. The noise's shift register pauses.

### Mixing

`mix_samples()` runs at every frame step and `$4017` apply, after catching all channels up to the
cycle before, and at the drain. So the delta buffers cover at most 7458 cycles, and their 448
entries suffice up to about 105 kHz. The RP2350's half speed needs that rate: a second of NES time
then lasts two seconds, so playing 48 kHz takes 96,000 samples per second of NES time.

Per sample, without branches:

1. Running sums of the deltas give the averaged pulse and TND levels.
2. Nonlinear lookup tables (NESdev's formulas, in flash on the boards), interpolated linearly, mix
   the two levels.
3. A one-pole DC-blocking high-pass filter, at about 40 Hz for a 48 kHz output.
4. Output as mono `int16_t`, without clamping: the tables are scaled by 0.999, so that the loudest
   mix and the DC blocker's output fit.

Rejected:

* Finer mix tables without interpolation, which would take about 3.5 KiB of RAM to save 0.15% of an
  RP2040 frame. A lower sample rate would save more.
* Skipping the mix while silent.
* Skipping synthesis when nobody listens: there's one code path, and benchmarks keep measuring it.
* One noise loop per tap.


## Expansion audio

A cart's sound (MMC5, VRC6, VRC7, Sunsoft 5B, Namco 163, the Famicom Disk System) is a third mixer
input, added linearly after the tables (`apu_mapper.hpp`).

* **The mapper owns its channels** and their saved state. It synthesizes them lazily, by the same
  catch-up rule as the APU, and records level changes with `apu_add_expansion_delta()` into a buffer
  of its own. `mix_samples()` first catches it up (`Mapper::catch_up_audio()`), and `resync()`
  restarts it (`Mapper::resync_audio()`). Saves catch it up to `cpu_time - 1`, so that equal states
  give equal bytes.
* **One gain for all chips.** A chip's full-volume square is about 1.4 times as loud (2.7 dB) as an
  APU square, between the 0 dB of early Famicoms and the 6 dB of later ones (NESdev forum, thread
  17741).
* **Only carts with expansion audio pay for it.** They use a variant of the mix loop that clamps,
  because the sum may exceed the APU's range. That variant stays out of line: on the boards, LTO
  inlines the drain into the per-scanline handover only while the drain is small, and losing that
  inlining cost 0.5% on RISC-V.
* **RAM on the boards.** The buffer takes the end of the mappers' code slot
  ([firmware.md](firmware.md#mappers)). The loop variant (about 0.5 KiB) stays in RAM for all carts:
  in the slot, it would leave the MMC5's family almost no room.

The chips:

* **MMC5.** Its squares share the APU's code (`apu_square.hpp`), and are muted below period 8 like
  the APU's.
* **Namco 163** is the costliest. Its channels' positions live in the chip's RAM, where the game can
  read them and save states include them. So they're stepped for real, for every channel that plays.
* **Sunsoft 5B.** Its squares are louder than the others'.
* **VRC7** follows emu2413 (`vrc7_fm.hpp`, `scripts/test_vrc7.sh`), at NSFe's level: its "pseudo
  square" instrument is 11 dB louder than an APU square, and the 2.7 dB gain above doesn't apply. It
  computes samples at the output rate rather than the chip's, which is faster, and averaging the
  chip's samples down added audible false tones. It also multiplies a sine by a volume rather than
  adding logarithms. So its phases depend on the output's rate and aren't saved. Feedback makes its
  waveforms drift from emu2413's, though each frequency band stays within 0.25 dB. Rejected: writing
  its channels' loop by hand for the M0+, for 0.6% of a frame.
* **Famicom Disk System.** Its wave and modulator step every 16 CPU cycles, as on the chip, and
  that's where its cost lies. Stepping a tick at a time took 10% more instructions on the PC. So the
  ticks where neither an envelope nor the modulator steps run only the wave, in a tight loop, which
  brought the cost down to about 3% with the same output. Its level is the NESdev wiki's, 2.4 times
  an APU square at full volume. The chip's 2 kHz low-pass filter isn't modeled, so the sound is
  brighter than a console's.


## Draining

The API is in `emu.hpp`: `emu_set_audio_rate()`; `emu_audio_samples()`, which brings the channels up
to date, mixes, and returns the samples, removing them from the buffer; and
`emu_mixed_audio_samples()`, which returns only what is already mixed, far more cheaply. How each
frontend plays the samples is in [audio_output.md](audio_output.md).

* **The rate** is given in NTSC CPU cycles per sample (Q16), between 17 and 256: about 105 to 7 kHz,
  and 48 kHz by default. Setting it divides once, and the per-sample work never divides.
* **The core owns the output buffer**, which holds 2048 samples, a frame's worth at half speed.
  Drain it at least once per frame. A frontend that doesn't gets its last samples overwritten, but
  doesn't crash. Resets and state loads need no call from the frontend.
* **Frontends drain in `frontend_end_frame()`**, in every mode, so benchmarks include the synthesis.
* **The cart's sound** is also synthesized by `emu_mixed_audio_samples()`, which the board calls
  every 8 lines, to spread its cost. At each mix alone, VRC7 sound took the RP2040 longer than its
  lead ([firmware.md](firmware.md#two-cores-one-frame-buffer)), leaving scanlines unwritten.


## Differences from hardware

Deliberate:

* The ultrasonic triangle holds 7.5, and the noise's shift register pauses while silent.
* The MMC5's envelopes and length counters are clocked every 7457 cycles, as in Mesen. NESdev
  suggests 7424 from die images, unconfirmed.
* A VRC6 channel's timer restarts, rather than resumes, when enabled or unhalted.
* The 5B has no noise or envelope, which Gimmick!, its only game, never turns on. Its amplifier's
  compression above volume 14 isn't modeled either, as Gimmick! stays at 11 or below.
* The console's analog filters (a 14 kHz low-pass, and high-passes at 90 and 440 Hz) aren't modeled,
  only the DC blocker. So the output is louder than a console's recording: squares by up to 3%, the
  triangle by 7%, the noise by 30% and the DMC by 11-15%.

A known limitation: averaging each mixer input before the nonlinear table overstates the samples
where two inputs jump in opposite directions. Against a reference APU, the difference sits 30 to 64
dB below the music in games (46 at the median). The fix would be to mix at every change, across
channels in time order. Before adopting it, check where the difference sits in frequency, listen to
it, and count its cost on the M33 and Hazard3.


## Testing

`scripts/test_roms.py --area apu` runs the APU's timing test ROMs, which must all pass.
`scripts/test_audio.py` compares the audio of two builds, and some changes are judged by ear:
[testing.md](testing.md#changes-that-must-not-change-the-output) has the runs. After a change to the
`Apu` struct, run `scripts/test_save_state.py`.
