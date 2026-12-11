# Performance

What makes the core fast on the boards, what was tried and failed, and what is left to try. The
numbers are rough, and date from the time of each change. How to measure is in
[GUIDELINES.md](../../GUIDELINES.md#benchmarks) and [device.md](device.md#measuring), and the rules
that keep the emulation exact are in [architecture.md](architecture.md).

The boards' cores pay for every executed instruction and every memory access. They have no branch
prediction, and few registers: the M33 has fewer than Hazard3. Three cores matter: the RP2040's M0+,
and the RP2350's M33 (ARM) and Hazard3 (RISC-V).


## Where the time goes

Games spend most of their instructions waiting: `LDA $10; BPL` for a flag that the NMI handler sets,
`JMP *`, or `DEX; BNE` delays. Beyond that, a frame at normal speed goes roughly to the CPU loop,
the background drawing, the sprites, and the PPU dot handlers.

At 4x fast-forward, most frames are hidden ([architecture.md](architecture.md#hidden-frames)), and
only one frame in four is drawn. The time then goes more to stops than to the 6502 instructions
within the budget: the PPU dot handlers, events (mostly the APU's), I/O registers and, for about a
tenth of the frame, the bookkeeping of each stop (catching up, and granting a new budget).


## What the hot path relies on

Each of these was measured to help, and the code depends on it.

### CPU

* **Cycle budget**, which saves about 18% on both RP2350 cores. RAM and ROM accesses only decrement
  a counter, and devices catch up at the next stop
  ([architecture.md](architecture.md#cycle-budget)).
* **6502 state in locals** of `cpu_steps()`, with the address modes inlined. Rare opcodes run out of
  line, as functions called with a copy of the registers in memory: unofficial ones, BRK, RTI, PHP,
  PLP, `(d,x)`, `d,y` and `JMP (a)`, under 0.2% of the instructions outside idle loops. Keeping the
  common address modes out of line was slower. Inlining everything gave a loop of 55 to 63 KiB, for
  a few percent more.
* **Lazy N and Z flags.** `cpu.nz = val | (val << 8)` stands for both. The P register is built only
  for PHP, BRK, interrupts and tracing.
* **32-bit PC**, wrapped to 16 bits once per instruction, at the fetch. `Cpu::pc` stays 16-bit:
  making it 32-bit too lost GCC's separate dispatch table for opcodes fetched from ROM on Hazard3.
* **`prg_data` indexed by `addr >> 13`**, each entry offset by its start address, so ROM reads need
  no masking. `ram_data` stays a pointer: making it the array itself was slower.
* **Operand prefetch.** A fetch from ROM within the budget reads the opcode and the 2 bytes after it
  at once, and the address modes take their operands from there.
  * Hazard3 and the M0+ have no misaligned loads, so they read byte by byte. On the M0+, a `memcpy`
    became a library call that cost 17.5%.
  * The slow fetch (budget used up, code outside ROM, the last bytes of a chunk) reads the operands
    without side effects.
  * The prefetched bytes can't be stale, as no instruction writes before reading its operand. JSR is
    the exception, and reads its high byte again below `$8000`.
  * Each test of the fast path has its own `[[likely]]`. One on the whole condition sometimes made
    the slow path the fall-through.
* **No instruction counter.** `cpu_steps()` runs until `cpu_stop()`, which only the slow fetch
  checks. A counter cost a register, which pushed the PC or the budget into high registers on the
  M33.

### Data placement

* **Hot data is placed by the source** (`base/common.hpp`). GCC orders other globals by first use,
  and reaches them from shared base addresses (section anchors). So any edit could move them, which
  swung the RP2040 by up to 4%.
  * A section starts at a base. So a table or an array gets a section to itself
    (`MITE_HOT_RODATA_ALONE`, `MITE_HOT_BSS_ALONE`), and a file's small globals share one
    (`MITE_HOT_BSS`, `MITE_HOT_DATA`).
  * `hot_data.cpp` holds the globals of the CPU loop, of its catch-up and of the memory map. Adding
    more to it made Hazard3 faster but the M33 slower.
  * `scripts/test_hot_layout.sh` shifts the other data and checks that hot functions keep their
    sizes. An edit elsewhere can still change how GCC breaks ties between equal choices in hot code,
    which can't be prevented: the board benchmarks catch that.
  * No section anchors at all was slower on every core, and `alignas(128)` only suits the M0+'s
    bases.
* **Small fields first in hot structs**, and arrays last. The M0+'s and the M33's short loads reach
  offsets of 31, 62 or 124 bytes, depending on the field's size. With the placement above, this gave
  the RP2040 about 2%, and the others under 1%.
* **Code and data in separate SRAM banks** on the RP2350 ([firmware.md](firmware.md#ram)).

### Drawing

* **Background row plan** ([architecture.md](architecture.md#background)): 5 to 12%, by game and
  core. About 1 line in 8 rebuilds the plan, and rebuilding on every line would cost up to 6%. The
  check of its 80 bytes costs about 2%, but a write counter would need every writer of nametable
  memory to bump it.
* **Pre-shifted tile cache** on the M0+, Hazard3 and the PC, for 6 to 8% on the first two. The
  background tile cache is invalidated on every line, so a line's tiles share one byte offset within
  a word. A cached tile holds its 8 pixels, already shifted to that offset, in 3 zero-padded words.
  It's drawn with 3 aligned loads, an OR with the previous tile's last word, and 2 aligned stores.
  The edge tiles overflow into margins around the line buffer. The tag combines the cache's
  generation with the palette (and MMC5's bank): one comparison per tile, and a change of palette
  alone is fixed in place.
* **Byte slots on the M33.** The pre-shifted cache lost 2.6% there, as the fused tag comparison made
  GCC's allocator spill two values per tile. So the M33 keeps a cache of byte colors, and byte slots
  in the row plan (pre-shifted, the plan was 2.4 to 4% slower). Both formats share
  `ScanlineBackgroundLoader`, selected by `PRE_SHIFTED_TILE_CACHE`. The M33's cycles don't follow
  its instruction count here: its unaligned stores were cheap, and paired `ldrd` / `strd` made it
  much slower.
* **The row plan's tile copy unrolled**, from slot pointers: 2 to 3%.
* **64-slot tile cache**, down from 256, which frees 3 KiB. It only serves the rare backgrounds now.
  The worst game lost about 3%, and reading ExRAM at an offset from the nametable pointer won back
  the M0+'s loss on Gemfire.

### Build

* **`-O3`.** `-O2` gave 4.6 KiB less code on the RP2040, but about 7% more cycles.
* **LTO** for the firmware's C++, as one unit. Without it: 1 to 2.5% more cycles, and 4 to 7 KiB
  more code.
* **16-byte function alignment** (`-falign-functions=16`). Functions' starts stay in phase with the
  16-byte fetch block, at the same cycle counts as 32-byte alignment, with smaller images.
* **Word-aligned loops** (`-falign-loops=4`): under 1% on the M33, for a few bytes. The M0+ and
  Hazard3 don't need it.


## Compiler pitfalls

* **The opcode `switch`** keeps a range check on ARM that GCC won't drop, even with an unreachable
  default or `[[assume]]`. Hazard3 has none.
* **Small `memcpy` and `memset`** through pointers of unknown alignment may become library calls, or
  byte loops on RISC-V. GCC for ARM never inlines a fill past a few bytes. Use
  `mem_copy_aligned4()`, `mem_fill_aligned4()` or `std::assume_aligned`.
* **Register saves.** GCC for ARM saves, on entry and for every path, the registers that the
  heaviest path of a function needs. ARM has 4 scratch registers against Hazard3's 15. So rare heavy
  paths go out of line from short hot ones.


## Fast-forward

Hidden frames skip drawing, and the work that only drawing needs: the deferred evaluation of
secondary OAM, the overflow rebuild, the line setup for drawing, and most of the sprite loading.

Smaller wins: OAM DMA from RAM in chunks, `mem_copy_aligned4()` for the palette copy, and pattern
table selections filled only when they switch in the middle of a line.

The audio is still mixed while fast-forwarding. It costs under 3%, which isn't worth a risk to the
APU's exactness.


## Tried, not worth it

Don't retry these without a new idea.

**CPU**

* **Computed goto.** Replacing the `switch` with `goto *labels[op]` was slower on both RP2350 cores,
  and with GCC on x86, where the 256 inlined fetches grow `cpu_steps()` fivefold. It only wins with
  Clang on x86, whose `switch` build is slow to begin with, and even then it doesn't beat GCC's
  `switch`. GCC builds the firmware and the benchmarks, and Clang's desktop builds shouldn't run
  other dispatch code.
* **Running code from I/O space**, for `test_cpu_exec_space_ppuio.nes` and `_apu.nes`. It takes
  fetches that read open bus, and a real read of the next byte, for the registers' side effects: an
  RTS at `$2001` must clear the `$2006` toggle by reading `$2002`. Both ROMs passed, but the check
  in the slow fetch cost about 0.2% of the instructions in every game measured, and no game runs
  from there. Having `$4000-$5FFF` fetches read the high byte passes `_apu` alone, at no cost, but
  no game justifies it.
* **Zero-budget fetch peek**: starting an instruction at budget 0 instead of stopping. Fewer stops
  but more overrun cycles, a net loss on ARM.
* **Cheaper `run_overrun()`.** 70% of overrun cycles do real work, as the budget ends just before a
  relevant dot. A bulk skip of the quiet ones was within noise.
* **A read-modify-write's slow path as two write cycles**, each catching up, for 1.4 KiB less code.
  Punch-Out took 0.5% more cycles on both ARM cores.
* **Moving forward small fields that sit behind larger ones** (`Cpu::stop_requested`, `Synth`'s two
  `u16`s): slightly slower on the RP2040, and unchanged elsewhere. They aren't read often enough to
  pay, so hot structs only need their hot fields within reach.

**PPU**

* **The fused cache tag on the M33** (see [Drawing](#drawing)). Other shapes of the check were
  either worse, or won a code generation lottery that didn't survive a rebuild: comparing
  `tag ^ generation` against `ext`, one flag-setting `orrs` of two differences, separate
  `generation` and `ext` fields, or placement shifts.
* **Keeping the background tile cache across lines**, with the tile's fine Y and 4 KiB pattern table
  in the tag, and invalidation on CHR bank changes and CHR RAM writes rather than on every line. It
  was correct, but no faster. A tile's pattern row is its fine Y, which changes on every scanline,
  so an entry is only reusable within its line. Reuse across lines would need all 8 rows of a tile,
  about 24 KiB in the 3-word format, which isn't worth the RAM.
* **Background tile stores with aligned slots, or a misaligned writer**, shifting at every draw: no
  gain. Hazard3 traps on misaligned loads, and fixing bytes with shifts costs about 4 instructions
  per word wherever it's done. The pre-shifted cache shifts once per miss instead.
* **The sprite 0 test out of line**, to shrink the prologue of ARM's `ppu_tick_default()`. It helped
  ARM and hurt RISC-V, which sets up a stack frame on every call.
* **Checking `chr_latch` in the shared background loader**, for the pattern table switches in the
  middle of a line that it also draws. Punch-Out took about 1% more cycles. The loader latches
  unconditionally instead, and `latch_chr_banks()` checks the tile first.
* **Skipping MMC1's CHR update on writes that only change PRG**: at most 0.25% of a frame on the
  RP2040.

**Build and memory**

* **Copying ROMs to SRAM.** The flash's cache already serves over 99.7% of the reads.
* **RISC-V without compressed instructions**, `-falign-jumps=8 -falign-loops=8`, and
  `-mslow-flash-data`, which loads addresses with `movw` / `movt` everywhere: all slower.

The APU's rejected ideas are in [apu.md](apu.md#mixing).


## Ideas

* **Idle-loop skipping.** At a taken backward branch that closes a loop reading only RAM and ROM,
  nothing can change until a device or an interrupt acts. So the CPU could advance by whole passes,
  up to the budget. It's the biggest average gain: a third of the frame or more in many games,
  though nothing in a game's busiest frames.

  But the loops come in too many shapes. Next to two-instruction RAM polls, `JMP *` and `DEX; BNE`,
  there are loops that stir a random number in RAM, `$2002` polls, forward branches and table scans.
  A prototype of the first three shapes changed the output of many ROMs. In `branch_timing_tests`,
  even skipping a single pass of a `CMP $0A; BEQ` that waits for an NMI changed the result, and the
  cause wasn't found.
* **Skipping wait loops in the extra lines.** The devices stand still there, so nothing can end a
  loop that only reads RAM and ROM, and whole passes can be skipped exactly. Normal speed fits
  anyway, so the gain is fast-forward with overclocking.
* **Drawing on core 1**, which already encodes the video. Drawing is about 15 to 17% of core 0's
  work at 4x, and 25 to 30% at 1x. Core 1 would need each line's CHR bank pointers, palette map and
  mask, and core 0 would have to wait before writing nametables, CHR RAM or the palette while an
  earlier line is still being drawn.
* **Fewer stops per line.** About a tenth of a 4x frame is the stops' bookkeeping. But a stop
  removed may only turn into overrun cycles, which cost about half a stop, so this is the riskiest
  idea. Handling paired relevant dots (256 and 257, 341 and 1) in one call saves the dispatch only.
* **Assembly**, only if GCC still spills: a fast path for the hottest opcodes with the 6502's state
  in fixed registers, on the M33 first, or Hazard3's `Xh3bextm` for pattern bits. Merging sprites
  with `SEL` / `UADD8` isn't worth it, as drawing sprites takes 1 to 2% of a frame.
* **HDMI borders sent by the DMA** ([hdmi_output.md](hdmi_output.md#ideas)).
* **A benchmark script**: a game per common mapper, on every core, compared on the boards with the
  previous commit.
