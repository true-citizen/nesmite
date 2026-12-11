# Fast-forward and half speed

The speed goes from half to 4x (3x on the RP2040). On the board, Start+Right and Start+Left step it,
and `device.py run --speed N` sets it (0.5 for half). HDMI and composite work alike. The PC has the
same speeds, and shares the sound's time stretch.

The board's pacing is in `src/platform/pico/main.cpp`, and in `src/platform/mcu/`'s
`video/output.cpp` and `video/fast_forward.cpp`. The board's sound is in
`src/platform/mcu/audio/audio_stream.cpp`, and the time stretch in
`src/platform/common/audio/time_stretch.cpp`.

The board has a single frame buffer ([firmware.md](firmware.md#two-cores-one-frame-buffer)). The
screen reads it line by line, while the emulator writes the next frame into it, a few lines ahead.


## Half speed

Each frame stays on screen for two screen frames, and its sound plays an octave lower.

* **Even pacing.** The emulator spreads a frame's work over both screen frames, rather than rushing
  through it and then idling, so that the sound flows steadily.
* **Sound.** The APU makes twice the samples per frame (96 kHz of NES time), and its batches would
  be too big for the queue. So every 8 lines the sound is rendered up to the current time, rather
  than taken as the APU mixes it.
* **Overclocking** adds lines at the end of a frame, which delays the next one. Half speed has slack
  for that: a late frame catches up as its lines are written. Waiting for the next screen frame
  instead would lose a whole frame, and make the sound skip.


## Fast-forward

At 4x, the emulator aims to run 4 frames in the time the screen shows one (likewise at 2x and 3x),
though a heavy game may fall short. The screen can only show one of them, so only one is drawn. The
others get no scanlines, and the PPU skips drawing them
([architecture.md](architecture.md#hidden-frames)). Drawing is about a quarter of a frame's work.

* **Which frame is drawn.** Every 4th, so that motion is even. Drawing whichever frame is convenient
  could settle into draw, draw, skip, skip, which judders. `device.py` reports drawn frames that are
  unevenly spaced.
* **When it starts.** Started too early, it catches up with the screen, which is still showing the
  last picture, and has to wait. Started too late, it isn't ready when the screen starts the next
  picture. So the drawn frame waits for the right moment, judged by how long the last one took. If
  it's already too late, it's skipped, and the next frame is drawn instead.
* **The rhythm.** To keep the speed steady, frames start on a fixed schedule: 4 evenly spaced starts
  per screen frame. A frame that runs long delays the next, by up to a screen frame. When a drawn
  frame waits, the schedule moves with it, so it settles into the same rhythm wherever it began.
* **Falling behind.** When a game is too heavy to keep up, drawing costs it speed. So the board
  stops drawing frames until the emulator catches up, but still draws at least one frame in twice
  the speed (1 in 8 at 4x), to keep the picture moving. On the RP2040, this raised SMB3's speed at
  2x with 262 extra lines from 1.67x to 1.96x, compared with drawing a frame for every screen frame.
* **Waiting.** A waiting frame must start on time, so the emulator sleeps until the next screen
  line, and every line wakes it. When only lines with a picture woke it, it slept through the
  vertical blank, and frames due then started late.

The RP2350 runs 4x smoothly. The RP2040 runs 2x smoothly, and 3x only in lighter games (a little
more at composite's higher clock).


## Sound

Played faster, the sound would rise in pitch. `TimeStretch` keeps the pitch instead (WSOLA): it
builds the output from short pieces of the latest sound (21 ms), each faded into the last, and drops
what lies between them. To hide the joins, each piece is moved by up to 5 ms, to where it best
continues the last.

The amount of sound made between two pieces sets the speed, so a game that can't keep up slows its
sound down rather than breaking it up. The emulator keeps the 1x audio rate, without the nudging
that keeps the queue level at 1x.

This was chosen by ear, on RoboCop 3 and Kirby's Adventure (DMC samples), against Rubber Band and
ffmpeg's `atempo`. Playing one frame in 4, slowing the synth timers, or pausing it between the
frames played all sounded rougher or more metallic. Longer pieces (43 ms) sounded the same.

On the board:

* **When a piece is made.** The screen's clock times the pieces, so that they come at a steady pace
  however unevenly frames run. A piece is made whenever the queue runs low, checked every 8 NES
  lines, and on every screen line while the emulator waits. When pieces were made as the sound came
  in, they arrived in bursts, with the waits between frames in between, and no queue level could
  avoid both running dry and overflowing.
* **Uneven frames** leave uneven amounts of sound between pieces, so a piece may repeat a few
  milliseconds of sound.
* **Speeding up.** The queue kept at 1x is too short to bridge the wait for the first piece. So the
  sound plays unstretched until the first piece can be made. Meanwhile the first frame starts at
  once, and drawn frames don't wait for their moment. Without this, switching speed every 20 frames
  ran SMB3's sound dry a dozen times in 20 seconds.
* **Slowing down.** The next frame may wait for the screen. So that the sound has no gap meanwhile,
  the end of the last piece goes in first.
* **Cost.** Mostly the search for where pieces join, which uses the M33's dual multiply-add on ARM.
