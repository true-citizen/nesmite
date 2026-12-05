# UI

NESmite has two menus, the same on the PC and the board: a quick menu over the paused game
(`src/ui/menu.hpp`), and Home, the screen shown with no game running (`src/ui/home.hpp`). Both draw
with the overlay's font (`src/ui/overlay.hpp`). The settings, with their values and tips, are in
`src/ui/settings.cpp`.

The font is `tools/ui/font_5x5.txt`, which `tools/ui/font.py` turns into a header at build time,
with the buttons' icons.


## Behavior

* The picture is 256x240, with the menus inside its 256x224 safe area.
* Input takes effect on the next frame.
* Opening and closing menus, and switching between a game and Home, never drops the video signal or
  flickers.
* Up and Down move the focus, repeating while held. They wrap around only on a new press, so holding
  stops at the first or last entry. Left and Right change a value: a choice wraps around, a number
  (Volume, Overclock lines) stops at its ends. A activates an entry. It changes no value, except
  that it resets Overclock lines to 0.
* Text too long for its place slides back and forth: a list entry only while focused, the Home hints
  row always.

### Quick menu

Select+Start, in either order, opens it over the running game, which pauses. B or Select+Start
closes it and resumes the game. Buttons still held then stay hidden from the game until released.

It saves and loads states (through a picker of eight slots), sets the speed
([fast_forward.md](fast_forward.md)), opens the settings, resets the game, lists the shortcuts
(Help), and quits to Home, without confirmation. A Famicom Disk System game with several sides also
gets an entry that inserts the next side and resumes the game. Without storage (a board without a
card), saving and loading are dimmed and skipped, and the quick save's shortcuts do nothing.

In Settings, holding Select hides the menu and the dimming, to preview the picture, while the arrows
still change the value. Settings take effect immediately, and are saved when the quick menu closes.

### Shortcuts

Start works as a modifier key on controller 1 (`StartShortcuts`): Start+Down quick saves, Start+Up
quick loads, and Start+Left and Start+Right step the speed. The game then sees Start only when it's
released without a shortcut, as a brief press.

An imprecise D-pad shouldn't cause accidents. So a direction only counts when it's the only one
held, and each hold of Start allows one shortcut, or any number of speed steps. The quick save is a
slot of its own, apart from the picker's. They're always on, as practically no game needs Start held
with a direction.

The setting that flips A and B swaps them on both controllers on the way to the game, after the
shortcuts, and on controller 1 in the menus and Home. So A and B feel the same everywhere.

### Toasts

A failed save or load says why for a few seconds, in amber on a dark strip near the bottom, over the
running game. The frontends name what failed (`save_failure()`, `load_failure()`), and the reason
comes from the storage or the emulator (`emu_load_state()`), such as an old save's version.
Successes stay silent, as does loading a quick save that doesn't exist: the game's picture says
enough.

A new toast replaces the one shown, and starts its time over. The picker stays on screen while its
slot is saved or loaded, and shows the toast after a failure, which a button press also ends.

On the board, a toast over the running game changes between frames, once core 1 isn't drawing its
rows (`output_wait_outside_lines()`, a wait of a few lines at most), so that it doesn't tear.

### Home

Home has three tabs, and Select moves to the next. A row at the bottom shows the folder's path and
the buttons' hints, or a message until a button is pressed: progress in gray, errors in red.

* **ROMs** lists the folders and ROMs of a folder, sorted ignoring case, from Home's root: the
  board's SD card, or `../roms/` on the PC. Quitting a game returns here, with that game focused.
  Games with saves aren't marked: a game's saves are found by the CRC of its ROM, which takes
  reading the ROM. Before the first game, a notice in place of the list tells how to open the quick
  menu and lists the other shortcuts, until A starts the game, and while it loads
  (`quick_menu_notice_seen` in the settings). In a build for pico-bootLoader
  ([boards.md](boards.md#pico-bootloader)), B at the root goes back to its menu.
* **Recent.** Once a game has been started from Home, the root lists a `<RECENT>` folder with the 15
  ROMs opened last (FAT names can't hold angle brackets). ROMs dropped on the PC's window count too.
  Those started from the command line or by `device.py` don't, as scripts and tests start them.
* **Settings** lists them all on one page. Those the quick menu lacks come last, under Emulation,
  which tells the NES overclock from the board clock: the sprite limit, and the overclock's extra
  lines and where they go, before or after the vertical blank
  ([architecture.md](architecture.md#overclocking)). It's one number with a switch, rather than a
  number for each kind: both kinds at their most would nearly double a frame's work, and a player
  whose game breaks with one kind can try the other with one press. The settings are saved when
  leaving the tab. On the boards with HDMI from the HSTX, Resolution switches between 640x480 and
  1280x720 on A or once it loses the focus ([hdmi_output.md](hdmi_output.md#720p)). A notice in
  place of the tab then asks whether to keep it, and the resolution goes back after 10 seconds or on
  B, with the setting focused. On the boards with Bluetooth, BT PAIRING under Controls opens a
  notice that pairs a gamepad ([peripherals.md](peripherals.md#pairing)). It shows how many
  Bluetooth gamepads are connected, how to put one in pairing mode, and the progress, ending on the
  name of the gamepad that paired or connected, and in red if it then disconnects. It stays until B,
  which cancels a search. Without a card, the entry is dimmed: pairings need one.
* **About** shows the logo, the version (`project()` in the top `CMakeLists.txt`, bumped before each
  release), the copyright and a disclaimer. On the board, a line below the version names the chip
  and says whether the firmware runs on the RISC-V cores, uses PIO-USB, or found a PSRAM chip.

### Starting

* **Board.** Standalone, it starts in Home. `device.py play` and `run` start in Home without a ROM,
  and in that game with one. `run` drives Home with `--input`, and needs `--sd` for the card. A ROM
  from the card is first copied to the flash's ROM cache, unless the cache has it
  ([storage.md](storage.md#rom-cache)).
* **PC.** `mite` without a ROM shows Home, and with a ROM starts that game. Esc also opens and
  closes the quick menu, and the keyboard's Start and Select go through the shortcuts too.
* **Headless.** `mite_headless` opens the quick menu with `M` in `--input`, whose buttons then drive
  it. The game pauses, but the frame count goes on. Its save slots are kept in memory. Without a
  ROM, it starts in Home, which `--input` drives as it does a game, and a run that ends there prints
  `HOME`.

### What each build shows

* **Composite and LCD builds** hide the scaling mode and the scanlines. Composite's default palette
  is NES Signal, the PPU's own signal ([composite_output.md](composite_output.md#colors)), listed
  only there. The other builds default to the Mesen palette.
* **The RP2040** has scanlines on or off (black), as its core 1 lacks the time for dimmed ones.
* **Audio Out** shows when the build has several audio outputs, each with its own **Volume**. The
  volume starts lower with I2S or PWM, which often drive headphones, than over HDMI or on the PC,
  where the display or the PC has a volume of its own. Its gain is the percentage squared, as
  loudness follows the amplitude's logarithm: 50% is a quarter of the amplitude, about half as loud.
* **The PC** hides the scanlines. Whenever it shows the CRT picture
  ([crt_simulation.md](crt_simulation.md)), the CRT's two settings replace the rows of the color
  palette and the scaling mode. Its window can't be resized by dragging: Ctrl+1 to Ctrl+9 set its
  scale, and F11 toggles fullscreen.
* **Crop overscan** blacks out the top and bottom borders, or all four. The menus still show over
  them.


## Look

* **Font.** 5x5 capitals in 6x10 cells: 42 columns, with 2 pixels of margin on each side, and 24
  rows. Each glyph has a black shadow one pixel down and right, and its pixels are shaded from light
  at the top to dark at the bottom, in ZSNES's style. Lists and forms use a row per item.
* **Colors.** Gray text, dim gray for tips and empty slots, amber for the selection (shaded text, no
  bar), and red for errors and warnings. Only Home uses red, because each overlay color costs a slot
  in every line's colors.
* **In-game menus.** A see-through band across the screen, without lines or a title (the picker has
  one), with the menu centered in it. The game shows at 20% brightness in the band and 75%
  elsewhere.
* **Home.** A dark slate background that darkens downwards, beveled tabs (the selected one pressed),
  two-tone separators, and a beveled scroll bar thumb.


## Design

### Overlay

In-game menus are an overlay that the output draws over the frame buffer, which is never touched.
The paused game's picture stays intact, so closing or hiding a menu needs no restore, and the
overlay also works over a running game, for the toasts.

* **Cells.** The overlay is a map of the 42x24 grid. Each cell is a glyph and a color ramp, a byte
  each, or empty (see-through).
* **Glyphs** have 2 bits per pixel: see-through, shadow, text, and a spare level, drawn as the
  shadow until something needs it. The font is kept in RAM. A button's icon spans several cells,
  each a glyph of its own (`ICON_*`), and a solid block stands for the characters the font lacks. In
  a text, an icon is one character (`TEXT_ICON_*`), which the menus and Home expand to its cells.
* **Ramps** give the shading. A ramp maps the levels of a cell to colors that depend on the pixel
  row within the cell. On the board, the color table of each line has 4 overlay colors after the
  game's 32: the shadow, and the text color of each ramp at that row of the glyphs. They're encoded
  again when the row's shade changes, so shading costs nothing per pixel.
* **Dimming.** Each row of cells has a brightness for the game's colors. Where it changes, at the
  top and bottom of the band, core 1 encodes the line's 32 colors again, ahead of its window, as for
  an emphasis change in the middle of a frame.
* **A band, not a panel.** A band across the screen keeps the dimming per row. A see-through panel
  of any other shape would need a second, dimmed copy of each row's colors for the pixels inside it:
  about 3.3 KiB more, and twice core 1's encoding of colors.

On the board, core 1 unpacks each line into bytes, writes the overlay's pixels over them where they
aren't see-through, then encodes them (`src/platform/mcu/video/output_line.inc`). It looks for the
columns with glyphs once per row of cells, and skips the glyphs' rows that have no pixels. It takes
the overlay and the palette 2 lines before a frame's first line, and core 0 changes them only in the
vertical blank before that (`output_wait_for_blank()`), so they never tear.

The PC programs keep the frame as the board does, as palette indices with each line's colors
(`FrameBuffer`), and decode it with the overlay when showing or capturing it. So captures and tests
show what the board shows, and a paused game can be shown again. In the CRT picture, the decoder
mixes the overlay into the signal, as the board's composite output does.

### Home

Home owns the frame buffer and redraws all of it on every frame, through the same scanline path as
the emulator: palette indices, and 32 colors per line. So it isn't bound to the overlay's grid, and
draws bevels, separators and text at any position. Each line is drawn on its own, by drawing code
clipped to it. Home shares the font, the colors and the widgets' logic with the in-game menus.

**The list** (`RomFolder`, shared by the PC and the board) lives in memory lent by the frontend. On
the RP2040 that's the cart RAM pool, which is idle while Home shows, and on the RP2350 a 64 KiB
buffer of its own. It holds an offset per entry, then the names, sorted as they're added, and fits
over a thousand names. A ROM's name is kept without its extension, after a byte that gives the
entry's kind, whether the extension is `.fds` rather than `.nes`, and which of its letters were
capitals. So sorting compares titles only, and the file's name can still be rebuilt exactly.

**Large folders.** A folder may hold far more names than fit, so only a run of its sorted list is
loaded. Each read goes through the whole folder, counting its entries (for the scroll bar) and
keeping those that come next after a given entry, or before it when scrolling up. Scrolling past the
run reads the folder again, and keeps an eighth of the loaded names for turning back. Most names are
dropped after a comparison or two, and those pushed out are only removed once the memory fills, so
sorting takes little of a read's time. The folder path and the entry that bounds the run (the start
of its title) are kept separately from the list, so that the folder and the focus survive a game.
Hundreds of names sharing that start would stop the list at the run's end.

**Recent ROMs** are a text file, `mite/recent.txt`: one path per line, from the root with a leading
slash, newest first. `RomFolder` lists them by reading the file into its memory and ending the lines
in place.

* They need no CRC, size or date: a changed file is simply the new one, and the flash cache checks
  its own copy.
* A ROM dropped on the PC's window comes with an absolute path. It's made relative to the root, with
  `../` if it lies outside, so that a ROM dropped and then opened from Home is listed once.
* The file is rewritten once a ROM is read, unless that ROM is already on top, and before the
  emulator takes the pool, so a ROM that the emulator refuses stays listed. On the board, that's a
  card write behind `LOADING...`.
* A write cut short loses the entries past the cut, and a path cut in two reads as a missing ROM.
  Lines without a leading slash are ignored.
* `mite_headless` lists none unless given `--recent PATH`.

**Colors.** Home has its own colors, after the NES's 64 in the palette (`select_home_palette()`). So
when switching between a game and Home, the lines still on screen keep their colors. Each line's 32
colors are the background shade of its band and Home's other colors, with a set per 10 lines: 24
sets per frame, within the board's 32. The separators' light line and the list highlight darken
downwards with the background, each a palette entry per band.

The palette can grow to 255 colors, as the lines' color indices are bytes, and 0xFF stands for none.
Cover art could use that, though each of its lines would still show at most 32 colors. With no game
loaded, the cart RAM pool is free for such data.


## Ideas

* Lowercase glyphs for ROM names, should all capitals read poorly.
* Text that slides within a field of an in-game menu. It would get a few glyphs of its own, which
  core 0 redraws shifted on each frame. No in-game text needs it yet.
* If RAM gets tight, the font and icons can move to flash at a known address, with `device.py`
  updating them when they change.
