# Architecture

How the core fits together, and the rules that keep it fast without changing what a game sees. The
code has the details, and this page is the map. The APU has its own page ([apu.md](apu.md)).

The core (`src/emu/`) knows nothing of a platform. A frontend supplies the ROM, the input and a
place for each scanline through the `frontend_*` hooks (`frontend_emu.hpp`), runs frames with
`emu_run_frame()`, and drains the audio. The core hands scanlines over as palette indices rather
than RGB, and the 32-color palette only when it changes.


## Time

The CPU, the PPU and the APU share one clock, `emu.cpu_time`, in CPU cycles. It's a `uint32_t` that
wraps: compare times with signed differences, and keep every timestamp within 2^31 cycles of it. The
PPU's position is `emu.scan_y` and `emu.dot`, at three dots per CPU cycle.

Nothing runs per cycle unless it has to. Devices keep the absolute times of what they do next
(**deadlines**), and the CPU runs ahead on its own until one is near.

### Cycle budget

`cpu.budget` is how many cycles the CPU may run before something needs attention: the next PPU dot
that matters (`first_relevant_dot_for_tick`), the next event (`next_event_time`), a DMA or an
interrupt. RAM and ROM accesses, opcode fetches included, only decrement the budget, and leave
`emu.cpu_time` behind. In typical games, about 95% of opcode fetches are served this way.

Any other access (a register, the mapper, open bus) is a **stop**. It first brings `emu.cpu_time` up
to date: it adds the cycles skipped within the budget at once, and runs any beyond it one by one.
Then it runs the access with the devices ticking, and grants a new budget. So hardware always sees
the exact time, but nothing may rely on code running every cycle.

* **Overrun.** An instruction may end a cycle or two past the budget, but only with accesses that
  the PPU can't notice. `run_overrun()` then runs the devices' side of those cycles one by one, so
  the CPU never runs a cycle twice. One approximation: a DMA that starts in an overrun cycle sees a
  read of `$0000`.
* **Skipping devices.** An access may skip the PPU dots before it, if `can_skip_devices()` shows
  that none is relevant and no event or DMA is due. It still ticks the dots after it, which the
  access may have made relevant.
* **Interrupts.** The budget ends at an instruction that clears the I flag while an IRQ is active
  (`cpu_revoke_budget_if_latching()`), since interrupts are polled from there on.
* **Not saved.** The budget isn't part of a save state. Anything that changes devices outside a CPU
  access, such as a reset or a load, must reset it.

A frame ends with `cpu_stop()`, called from `emu_end_frame()`. It also makes the next cycle an
event, so the budget runs out and `cpu_steps()` returns right after the current instruction.
Otherwise the frame would end wherever the budget ran out, which depends on when it was last
granted. A game polling `$2002` keeps renewing it, so the CPU could run on into scanline 261, too
late to save a state.

[testing.md](testing.md#changes-that-must-not-change-the-output) has the runs that check a change to
the budget or to skipping.

### Events

`next_event_time` is the earliest of three times: `apu_deadline`, which is always set; the mapper's
deadline (`emu_set_mapper_deadline()`, for PCBs with timed IRQs); and, while the CPU is stopping,
the next cycle. Once `cpu_time` reaches it, `run_due_events()` calls `handle_events()`. A missed
deadline fires late, and debug builds assert that every deadline fires on time. Anything that
changes a deadline must call `emu_update_next_event_time()`.

A CPU cycle runs in this order: the DMA check, `cpu_time++`, two PPU dots, the events, the memory
access, the third PPU dot, then interrupt polling. So an event at cycle T runs before T's memory
access, an IRQ it raises is polled in T, and a DMA it requests starts at T+1.

DMA cycles run events *after* their memory access. So APU code reached from a DMA access works at
`cpu_time - 1`.

### Overclocking

Overclocking adds lines where only the CPU runs. Games get more time per frame, so they slow down
less. There are two kinds, and some games break with one but not the other. The settings offer one
at a time, though the core could run both.

**Post-render lines** (`emu_set_extra_postrender_lines()`) come after the picture, before the vblank
NMI. When line 240 starts, the PPU repeats it that many times before the frame ends
(`emu_begin_extra_postrender_lines()`). Frames still end on the last line 240.

**Vblank lines** (`emu_set_extra_vblank_lines()`) come after the NMI, before the pre-render line.
The PPU repeats line 260 (`emu_begin_extra_vblank_lines()`), so vblank lasts longer. The NMI still
comes right after the picture. So a game whose work for a frame always runs past the NMI on a
console still does, whereas post-render lines may let the work finish first. The Addams Family -
Pugsley's Scavenger Hunt corrupts its tiles when that happens. Three rules keep vblank lines safe:

* **Only a vblank that began with an NMI gets them** (`vblank_nmi`). Games run with the NMI off
  while they start up or load a screen. Turning the NMI on during vblank raises one right away, and
  in a longer vblank, that NMI may come when the game doesn't expect it: Gimmick! hangs at startup.
* **A handler that turns the NMI off while it runs keeps the lines**, as the NMI was on when vblank
  began.
* **The vblank flag clears as the lines begin.** Code running during them would run after vblank on
  a console. A handler that turns the NMI on again would otherwise get a second one in the frame:
  Kirby's Adventure then runs its logic and music twice.

Post-render lines end before the point where frames end and states are saved, and vblank lines start
after it. So neither needs saved state, and a state loads with any setting.

**The devices stand still.** The sound, the APU frame counter and the mapper timers see a normal
frame, as everything that keeps time is delayed by the lines' length. That length is rounded down to
an even number of cycles, to keep the APU's cycle parity. Multiples of 6 lines need no rounding.

* The APU (`apu_pause()`) and the mapper (its deadline, and `Mapper::pause()`) shift every timestamp
  they keep. A new timestamp in either must be shifted there too.
* The CPU's accesses to them during the extra lines take effect when they resume. So APU and mapper
  code reads the time with `emu_device_time()` rather than `cpu_time`.
* Writes that the CPU made far apart then take effect together. Sound drivers restart a DMC sample
  with two `$4015` writes, a disable and an enable, and the disable's delay would stop the restarted
  sample. So during the extra lines, a write that enables the DMC first applies a pending disable
  (`emu_devices_frozen()`). Without this, Kirby's Adventure lost most of its drums with vblank
  lines.

**Sample players drop the lines.** Some games play samples by writing `$4011` in a loop. Their
writes during the extra lines would all take effect at once, which garbles the sound. So the extra
lines are dropped while a game does this. `pcm_writes` counts the writes since the start of the
previous extra lines: 8 or more during the picture drop the post-render lines, and 2 or more in
vblank drop the vblank lines.

Sample players write `$4011` dozens of times per frame. Among the other games, only Mother and
Famicom Wars write it twice in vblank, in a frame or two. Counting new nonzero values instead also
dropped the lines in Kirby's Adventure and StarTropics II, which adjust the volume balance with a
write per frame. The count restarts in `emu_run_frame()`, so it's never part of a save state. That
works because the CPU stops at the same place in every frame.

### Dendy games

A Dendy (the Russian and Chinese Famiclones, timing 3 in a NES 2.0 header) behaves like an NTSC
console in everything that games time, except for 50 more lines between the picture and the NMI,
which make 312 lines at 50 Hz. Some of its games need these lines. So Dendy games get 50 extra
post-render lines, on top of the overclock's.

The devices stand still during these lines, while a Dendy's keep running, but the result is much the
same. Against a build with the devices running through them, 38 of 41 games drew the same pictures.
Without the lines, only 18 did, and a pirate Dragon Quest crashed at boot.

A Dendy PPU is like a PAL one in two ways: odd frames don't skip a dot, and PPUMASK's red and green
emphasis bits are swapped.

In these games, a `$2002` read just before vblank doesn't suppress the flag. Without the skipped
dot, their frame is a whole number of CPU cycles, so a wait loop could otherwise hit that dot in
every frame and never see vblank.

The frame rate stays at 60 Hz, the firmware's output rate, so games that time their speed and music
by frames run 20% fast. Music that keeps time with the APU's frame counter has the right tempo. With
the devices running through the lines at 60 Hz, the sound would play 19% too high.


## Memory

* **Cart RAM** comes from one pool (`MEM_POOL_SIZE`), sized for the largest supported PCB unless the
  build caps it (`MITE_CART_RAM_KIB`). Bigger carts don't load.
* **Banks.** The mapper selects banks with the `set_*_bank_*()` helpers (`memory.hpp`), which update
  the pointers that the CPU and the PPU read through. `prg_data[addr >> 13]` is offset by its start
  address, so a ROM read needs no masking. `chr_data[8]` holds 1 KiB chunks, and `chr_bg_data[8]` is
  the same for background fetches, as MMC5's 8x16 sprites use other banks than the background. PRG
  banks are indexed by 8 bits, so a ROM has at most 255 of them. CHR ROM is capped at 1 MiB.
* **Nametables.** A `NametableLayout` is a page map: 2 bits per nametable choose a 1 KiB page of
  `vram_data`, in the encoding of MMC5's `$5105`. The mirroring modes are constants of it, so the
  PPU needs no code per layout. Pages can be made read-only (`vram_read_only_pages`).
* **Extended attributes** (MMC5) give each background tile a palette and a CHR bank from ExRAM. They
  are a third kind of background, with its own tile cache tags.
* **A ROM's trainer** is copied to `$7000` at power-on (mapper hacks use it), over the battery RAM
  that the frontend restored after `emu_initialize()`.
* **Code fetched from I/O space** (`$2000-$5FFF`) reads as 0, so code can't run from ExRAM.

### Open bus

A read that nothing answers gets what was last on the bus, which some games depend on. Three cheap
approximations cover them, away from the hot paths:

* **CPU.** Unmapped reads return the address's high byte, which is usually the last byte the
  instruction fetched. That's why `$4016` and `$4017` read `$40` or `$41`, which six Mindscape games
  insist on (Paperboy), and why `$6000-$7FFF` reads as `$60-$7F` on carts without PRG RAM (Low G
  Man). It's wrong after a page crossing or a DMA, with no known harm. At worst, a DMC read that
  lands on the last controller read costs an extra read in games that compare the whole byte and
  read until two reads match (The Last Starfighter). The PC build returns the DMA's last byte to the
  read right after it, as test ROMs (AccuracyCoin) time the DMC by it.
* **PPU registers.** `ppu.io_bus` holds the last value that went through them. The write-only
  registers return it, as do the unused bits of `$2002` and of palette reads. Its low 5 bits are
  kept in `ppu.status` too, so polling `$2002` needs no merging. It doesn't decay as on a console,
  where bits fade within about a second, which only `ppu_open_bus.nes` notices.
* **Disabled CHR** (mapper 185). Reads return the address's low byte: all the CHR banks point at one
  1 KiB buffer filled on reset, so drawing and `$2007` need no check. Bit 0 is set, though on a
  console only the PCB of Mighty Bomb Jack's first version pulls it up. That game waits for `$0000`
  to read as nonzero, and the other games' checks only need a value that differs from the CHR ROM's.

### Family BASIC keyboard

Family BASIC, and the programs written with it, read the Famicom's keyboard through `$4017`. A held
key reads 0, and so does an empty port, so without a keyboard every key seems held. The older
versions of Family BASIC then hang on a green screen, and the last one asks for the keyboard.

So a cart whose NES 2.0 header names the keyboard as its expansion device gets one plugged in, with
no key held (`keyboard_read()`). The program starts, though nothing can type into it yet.


## PPU

Timing and drawing are separate. The timing state is exact: `ppu_tick()` runs per dot, on the dots
that matter. Drawing reads only its own snapshot of the line (`ScanlineDrawState`) and its caches.
What games observe (the sprite 0 hit, the overflow flag, the mappers' line counters, the NMI's
timing) is computed separately from the drawing.

### Background

The lines of a tile row read the same nametable and attribute bytes. So most lines are drawn from a
row plan: the distinct tiles in the row, and which one goes at each position. Each line checks the
plan's copy of those 80 bytes, and rebuilds the plan if they differ, so no writer has to invalidate
it. It then decodes the distinct tiles at its fine Y, and copies them into place.

Some backgrounds use a tile cache per line instead: those with pattern table switches in the middle
of a line, CHR latches, or MMC5's extended attributes.

MMC5's vertical split is drawn over the line afterwards. It replaces whole tiles at fixed places on
the screen, wherever the scroll is, so the tile loaders don't need to know about it. The background
pipeline and the sprite 0 hit test read its tiles directly.

### Changes in the middle of a line

Raster effects change how a line is drawn while the PPU draws it. Super Mario Bros. 3, for one,
turns rendering off and back on and rewrites the scroll where the level meets the status bar.

A line is drawn all at once, at dot 256, from its snapshot. So a change before then first draws the
pixels before it from the old values, and keeps them (`draw_scanline_until()`). That covers the fine
X scroll, the left-column clips and rendering being turned on or off. The colors are the exception:
a line has one palette, emphasis and grayscale setting, those in effect at dot 65.

The drawing assumes regular fetches: the line's first two tiles at the end of the previous line,
then one every 8 dots, along V (the PPU's address register) from `start_v`. Three things break that:

* **V written while fetching**, by `$2006`, or by `$2007` during rendering. A tile can then mix the
  old address and the new one. V takes a `$2006` write 3 dots later, which only shows during
  rendering.
* **Rendering turned back on** at a point where its fetches show. The PPU's shift registers still
  hold what the fetches left when rendering stopped, possibly lines before, and the first tiles show
  that.
* **Banks or the nametable layout switched while fetching.** A tile reads its nametable byte,
  attribute and pattern bytes 2 dots apart and shows up to 16 dots later, so the tiles around a
  switch mix old and new reads. Ninja Gaiden II switches the layout during line 112's last fetch.

In all cases, the pipeline that the hardware fetches through runs dot by dot (`PIPELINE_STEPPED`),
and its pixels replace the drawn background, under the sprites. Once two tiles have been fetched
regularly, the drawing takes over again with a new `start_v`. So a normal line costs nothing, and a
raster effect a few tiles.

When rendering stops, `pipeline_stop()` computes the pipeline's state from the regular fetches. That
state is part of a save state, because it can show up frames later. CHR latch games (MMC2, MMC4)
keep the regular drawing: stepping the pipeline draws ahead, which would switch their CHR banks
early.

The shift registers behave as the "BG Serial In" test shows.

**Comparing with Mesen.** Expect raster effects a few CPU cycles apart in many frames. Mesen lets an
NMI through right after a taken branch, where NESdev, and the CPU here, hold it for one more
instruction. A game that waits for vertical blank in a loop of a load and a branch then starts its
NMI code 3 cycles apart, and the raster effects that follow move with it. A local build matches
Mesen if `br()` (`src/emu/cpu.cpp`) keeps the NMI bits of `cpu.interrupt_flag_history`.

### Hidden frames

When the frontend returns `nullptr` from `frontend_get_scanline()`, as fast-forward does, the frame
is hidden and its drawing is skipped. The choice is per frame: at dot 1 of scanline 0,
`frame_hidden` still holds the previous frame's answer.

Hiding a frame must not change what a game can observe, so a hidden frame still provides:

* **The sprite 0 hit.** It needs sprite 0's position and pattern (`detect_sprite0_hit()` uses the
  sprites loaded at dot 257), so sprite 0's line still loads its sprite.
* **The overflow flag.** Lines with at least 8 sprites are still evaluated, until the flag is set.
  Past 8, the hardware's search for a 9th sprite is buggy (`find_sprite_overflow_dot()`): it can set
  the flag with only 8, and miss a 9th. Bee 52 polls the flag during rendering.
* **`$2004` reads** during rendering, which return secondary OAM bytes (Micro Machines).
* **The saved state**, which includes secondary OAM and whether it holds sprite 0. The deferred
  evaluation of sprites is flushed before saving.
* **The background pipeline**, which runs dot by dot whether or not the frame is drawn.
* **CHR latches** (MMC2, MMC4), which see the pattern reads. Those games' hidden frames still draw
  the background and load all sprites.

[testing.md](testing.md#changes-that-must-not-change-the-output) has the runs that check a change to
any of this.

### Sprite limit

The PPU shows at most 8 sprites per scanline, so games flicker when more share one. With the limit
off (`emu_set_limit_sprites()`), up to 32 are drawn, behind the first 8. The extra ones are loaded
only for drawing: on shown frames, from the OAM cache, when a line overflows, and without latching
CHR banks. What games observe is still computed from the 8 in secondary OAM.

Up to 24 sprites were seen on a line in games (Kirby's Adventure), or 64 where unused sprites are
piled up. Drawing them costs little, even in crowded scenes.

Some games hide sprites on purpose with the limit, by stacking 8 at one position: Gauntlet does it
on most lines. So a line that has 8 sprites in a row at the same position keeps the limit.


## Mappers

`Mapper` (`mapper/mapper.hpp`) has one hook per interaction, and a mapper overrides only those it
needs:

* register writes in `$4020-$FFFF`
* `soft_reset()`, for multicarts that return to their menu
* `update_scanline_counter()`, for counters that follow PPU dots
* `on_ppu_a12_rise()`, for the MMC3's counter
* `on_deadline()`, for timed IRQs
* CHR latches (MMC2, MMC4)
* PPU writes that CHR ROM drops (Waixing FS303)
* changes of PPUCTRL's pattern tables and sprite height (MMC3, MMC5)
* expansion audio, a third mixer input that the mapper synthesizes
  ([apu.md](apu.md#expansion-audio))

The supported mappers, with their bank sizes, are listed in `MAPPER_TYPES` (`mapper.cpp`).

* **State.** A mapper's whole state is one trivially copyable struct, returned by `state()`. What is
  derived from it is rebuilt in `on_state_loaded()`.
* **Variants.** A mapper chip's PCB variants are one class that checks the variant at run time
  (`Mmc3Mapper`). A template would copy the code per variant.
* **Families.** On the boards, a mapper's code is loaded together with the rest of its family
  (`FAMILY`, see [firmware.md](firmware.md#mappers)), into a slot of fixed size. The MMC3's PCBs
  outgrew one family. Those with outer banks (multicarts and some clones) form a family of their
  own, where `Mmc3Mapper`, a template on the family, has a second copy without the other PCBs' code.
* **CHR latches.** The PPU's CHR latch paths are slower. So a mapper whose latch can be off (J.Y.
  Company's) tells the PPU when it turns on or off (`ppu_update_chr_latch()`).
* **MMC5** (mapper 5) is the most involved, and its header's comments list its limitations. Its
  scanline IRQ is approximated from a PPU dot (`ppu_set_scanline_counter_dot()`) rather than from
  the PPU address bus, and the ExRAM fill-mode page isn't saved but rebuilt on load.

### Adding a mapper

Existing mappers of a similar shape are the best guide. These notes aren't a procedure: they're what
has cost time or gone wrong so far.

* **Sources disagree.** NESdev is the primary reference. Mesen helps fill its gaps and ambiguities,
  but some of its numbers are tuned to particular games. When they disagree, logging what the games
  write often settles it.
* **Code space.** On the boards, a mapper's code and vtable run from a 6 KiB slot that its family
  shares ([firmware.md](firmware.md#mappers)). The code is largest on the RISC-V builds, where
  `objdump -h` lists the sizes.
  * Inlined copies of a helper cost hundreds of bytes, so `MITE_NEVER_INLINE` tends to pay.
  * A class derived from another must share its family.
  * A mapper's `FAMILY` must match the group that the linker script lists its class in. Otherwise
    the board loads another group's code, and crashes when the game starts.
  * A family with expansion audio gets about 1.8 KiB less, for that sound's buffer.
  * A new family is cheap. It suits a PCB that doesn't fit an existing one, with its own copy of
    what it shares (`VrcIrq<FAMILY>`, `Mmc3Mapper<F>`).
  * A new hook in `Mapper` adds an entry to every vtable, which counts most in
    `MAPPER_FAMILY_OTHER`, the family with the most mappers.
  * What runs a few times per frame can go to flash (`MITE_COLD`).
* **State.** A mapper object must fit `mapper_storage` (128 bytes). Saves should stay small, so
  don't duplicate what `mem_banks` or the PRG RAM's bank kind already hold.
* **Timed IRQs.** A counter that nothing can read needn't be stepped: `CycleIrq` and `Mapper18`
  catch up when written, and at a deadline. A deadline per counter clock would be costly, so aim it
  at the IRQ. A deadline also serves an IRQ that comes late (MMC5, RAMBO-1, TC0690), and
  `set_mmc3_trigger_dots()` covers counters that count A12's rises. Anything that keeps a time needs
  `pause()`, for overclocking. A time that a game checks by counting its own cycles must keep
  running instead (`Mapper68`).
* **Nametables at power-up.** `emu_hard_reset()` applies `cart.default_nametable_layout` after the
  mapper's `hard_reset()`, which overwrites a layout set there. So the power-up layout of a PCB
  belongs in `CartConfig::parse()`.
* **How far a test goes.** A title screen proves little. IRQ mistakes show in gameplay's screen
  splits, and a save only in a game whose second run plays differently. Mappers with timers are
  where runs with `--show-every` and `--overclock` find bugs.
* **Test pitfalls.** Piping `mite_headless` through `head` can kill it before it writes its
  captures, which looks like a game failing. `mite_headless --battery` reads its save differently
  from `mite` and the boards (`BatterySave`), so what a blank save holds belongs in
  `emu_blank_battery_ram()`, which both use.
* **Shared code.** Output comparisons can't see a slowdown, and PC numbers don't predict the boards.
  So for a change to code that other mappers run, compare cycles per frame with the previous
  commit's firmware (`device.py run` with its build). Hot functions' sizes (`nm -C -S`) show such a
  cost at once.
* **Records.** A new mapper belongs in [compatibility.md](compatibility.md) and in the README's
  list, with a game in the test plan's `save_state.txt`, and in `battery.txt` if it saves
  ([testing.md](testing.md#setup)).

### Famicom Disk System

An `.fds` file holds a game's disk sides. The frontend turns it into an iNES image of mapper 20
(`cart.hpp`), with the sides as its PRG ROM, padded to 64 KiB each. So the ROM cache, save states
and save folders handle it as any cart. Sides are counted from the file's size, as some headers
count more.

**The BIOS** is kept separately, because on a console it's in the RAM adapter, not on the disk.
There's one copy, `mite/bios/disksys.rom`, which the core gets from `frontend_get_fds_bios()`. If
it's missing, the frontend imports a known dump from the game's folder, recognized by its CRC
(`fds.cpp`). Failing that, a board takes the card's `/bios/fds-bios.rom`, where pico-infonesPlus
keeps it.

**The drive** (`mapper020.hpp`) runs byte by byte, on the mapper's deadline: a byte passes under the
head every 149 1/3 CPU cycles. So the drive costs nothing while its motor is off. The file has only
the disk's blocks. The gaps between them and their CRCs are made up as the head passes, which spares
a 64 KiB copy of the side. A block's size comes from its type, or from its file header.

When a file's data is followed by something other than a block or the blank end of the side, the
rest of the side runs on in the same block. Graphic Editor Hokusai and Jingorou hide their program
there from the BIOS, behind a file that claims a single byte, and read it as one long block with
their own loader.

**Changing sides.** Side A is in the drive at power-on. Most games ask for the other side with their
own message, then wait to see the drive empty and full again. So the quick menu's flip
(`emu_insert_disk()`) ejects the disk, and inserts the other side a second later, in emulated time.
The pending insertion is part of the mapper's state, so a save state taken in between keeps it.

Some games, such as the Virtual Console releases, ask the BIOS for the side without waiting. Before
reading, the BIOS checks the disk's ID against the one the game wants, a check that fails on a
console until the player inserts the right side. Here, the side whose ID matches goes in by itself,
if exactly one side matches. The core doesn't see the BIOS's code run, as it only reads ROM, so the
mapper recognizes the check as it starts the drive, by its return address on the stack.

Ejecting the disk whenever a game keeps reading the drive's status would also switch sides for games
that wait. It was left out: most games read the status on every frame, so it would eject the disk
after nearly every load.

**Saving.** Games save by writing to the disk, and the written bytes replace the side's data from
the head's position on. The disk itself can't change, as on the boards it's in flash. So each
256-byte piece that a game changes is first copied to the chip RAM (`mem_chip_ram()`, for what a
mapper chip holds beyond the PRG RAM), which is kept as the game's battery save. Only bytes that
really change count: Zelda's save takes 3 pieces. The chip RAM holds 19 pieces, as many as the
RP2040's cart RAM has room for, and changes beyond them are dropped with a warning.

**The sound** is the cart's expansion audio ([apu.md](apu.md#expansion-audio)), with its wave and
modulation tables in the chip RAM, after the copies.


## Save states

States are taken between frames, so rendering state that only lives within a frame isn't saved. Keep
them small: don't save what can be inferred or rebuilt after loading, such as the budget, the tile
caches, the APU synthesis state or the MMC5 fill page. In debug builds, every save is loaded back
and saved again, and the bytes must match.

### Format

A state is a header (a magic tag, the versions, the ROM's iNES header), the compressed payload, and
the FNV-1a hash of both, so it's written in one pass.

* **Values are saved as they are in memory.** So the serializer only takes types without padding
  (fill gaps with `padding_` fields). With fixed-size fields, the bytes are then the same on the PC
  and the boards.
* **States are streamed** (`Writer`, `Reader`) rather than held in memory whole, as the board passes
  them to `device.py` in pieces. A state in memory is checked before anything changes. A streamed
  one can only be checked once loaded, and a corrupt one resets the console.
* **Compression** (`state_codec`) is LZ77 with a 32-byte window, whose literals, offsets and lengths
  are coded by an adaptive binary range coder, as in LZMA. States come out about 40% smaller than
  with byte runs. The encoder needs no lookahead, as a match grows while any offset in the window
  still matches, and the encoder and decoder share a static model.

A state loads into any ROM whose iNES header gives the same `CartConfig`: what `Cart` derives from
the header, parsed again with the current rules and compared whole. The ROM's data may differ, so a
ROM hack keeps its saves. The cart's layout may not, as it would leave the mapper with state it
can't handle. Which states a game is offered is up to the frontends' save folders
([storage.md](storage.md#saves)).

### Versions

A state only loads into a build that wrote its format. But a change to one mapper shouldn't cost
every game its states. So the header has two format versions:

* the core's (`SAVE_STATE_VERSION`), for the CPU, the PPU, the APU and the memory
* the mapper's (`STATE_VERSION` in its class), for its `state()` and anything else that only its
  games save, such as mapper 30's flash layout

Bump the one that covers the change. Code shared by several mappers (the MMC3's scanline counter,
the VRCs' IRQ) bumps each user's. A forgotten bump goes unnoticed: the state is intact, so its hash
passes, and it loads into the wrong fields.

The header also keeps the version of the application that wrote it, in fields that keep their places
in every format. So a refused state says why: `OLD SAVE (V0.9.0)` or `NEWER SAVE (V1.1.0)`, decided
by the format versions.

From 1.0 on, battery saves must keep loading. They have no header, so a new format needs a new file
name. Save states are best effort: the core's state is saved as its structs' bytes, so reordering
their fields for speed changes the format.


## Battery RAM

A cart with a battery keeps its PRG RAM (`emu_battery_ram()`) across hard resets. With a NES 2.0
header, it keeps only the part given as PRG NVRAM: some MMC1 and MMC5 PCBs add an 8 KiB chip without
a battery (the first one on MMC1, the second on MMC5).

The frontends keep the battery RAM raw in `battery.sav` (`BatterySave`), as other emulators do. It's
written, if it changed, when the game closes or a state is saved, not as the game writes it: a card
write stalls the board for about 60 ms, and some games rewrite that RAM every second. Save states
include all the PRG RAM, so loading one also rolls back the game's own saves.

### A save beside the ROM

Some ROMs come with their battery RAM as a `.sav` file beside them, named after the ROM: a save from
another emulator, or data that the game needs. Kid Dracula (Castlevania Anniversary Collection)
keeps its screens there, and hangs on blank RAM.

When a cart with a battery starts and its folder has no `battery.sav`, the `.sav` file is copied
there, if it's the size of the battery RAM (`import_rom_sav()`). A file of another size is ignored,
so that the game can still save. Disk games are left out.

* The import happens before the cart is inserted, so the size comes from the header
  (`mem_battery_ram_size()`). On the board, the ROM path is kept in the cart's memory until then,
  and inserting the cart would overwrite it.
* Once copied, it's an ordinary save: the game's own `battery.sav` wins from then on, a loaded save
  state overwrites it, and resets keep it.
* Scripted runs (`mite_headless`, and recording or playing an input) start from that `.sav` too,
  because it comes with the ROM, but never from a `battery.sav` written by playing.

### Games that save to flash

UNROM 512 and GTROM games save by rewriting their own flash, but the ROM they run from can't change.
`FlashMapper` copies into RAM the first 8 KiB pieces that a game writes to, and points `prg_data` at
a copy whenever a bank switch maps its piece. So reads need no check.

The copies are kept in the PRG RAM's space, though writes to `$6000-$7FFF` don't reach them. That
makes them battery RAM like any other, with a byte each that says which piece it is. Writes to
further pieces are ignored. GTROM keeps two copies, because Anguna's two modes save separately.
UNROM 512 keeps one, which is all that its largest PCBs leave room for on the RP2040.
