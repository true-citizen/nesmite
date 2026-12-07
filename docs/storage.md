# Storage

Where NESmite keeps its files, and how the board reads them. The board's SD card holds the ROMs, the
settings and the saves. Its flash keeps a cache of ROMs to run from, unless a PSRAM chip holds the
running ROM. The PC uses the folder it runs from as the board uses its card, with the same files.

The files' layout is in `src/platform/common/storage/` (`data_files.hpp`). The board's filesystem
and ROM cache are in `src/platform/mcu/storage/`, and the drivers for the SD card, the flash and the
PSRAM in `src/platform/pico/storage/`.


## Files

Everything NESmite writes goes under `mite/`, on the card or in the PC's folder, except screenshots
on the PC ([pc.md](pc.md#keys)):

| Path | Holds |
| --- | --- |
| `mite/settings.cfg` | The settings |
| `mite/recent.txt` | The ROMs opened last from Home ([ui.md](ui.md#home-1)) |
| `mite/bios/disksys.rom` | The Famicom Disk System's BIOS ([architecture.md](architecture.md#famicom-disk-system)) |
| `mite/bt/<address>.mbp` | The Bluetooth pairings of a board, named after its radio address, as a card may move between boards ([peripherals.md](peripherals.md#pairing), `bluetooth.cpp`) |
| `mite/store/<crc>/` | A game's saves: `quick_save.mss`, the menu slots `save1.mss` to `save8.mss`, and `battery.sav` |

Files are rewritten in place, and opened only at the first write, so a save that fails before
writing anything leaves the old file intact. A save state cut short by a power loss fails to load,
because states carry a hash.

### Saves

A game's folder is named after its `RomId`: the CRC-32 of the ROM without its iNES header. So the
saves stay with a ROM that is renamed, moved, or given a corrected header.

* **Save states.** A state loads into a ROM if the emulator derives the same cart from both headers,
  and is refused otherwise ([architecture.md](architecture.md#save-states)). So a ROM hack can use
  the original game's states, once they're copied to its folder.
* **The newest slot** is found by the files' dates, so no other file has to record it. The board
  doesn't know the date, so it dates a slot it saves one tick (2 seconds) after the newest slot.
* **Battery RAM** is written when the game closes or a state is saved. If there's no `battery.sav`,
  a `.sav` file next to the ROM is imported ([architecture.md](architecture.md#battery-ram)).

### Settings

Settings are added and removed between versions, and players may edit the file on a PC. So the file
is text, with one `key = value` line per setting. The keys and values are the `Settings` fields and
their values, in lowercase with underscores (`palette = fbx_smooth`, `sprite_limit = true`,
`volume = 20`).

* **No version.** An unknown key or an invalid value is skipped, which leaves that setting at its
  default. So adding or removing a setting doesn't affect the others.
* **No check.** In a file cut short, the missing lines take their defaults, and a number cut short
  reads as a smaller one.
* **A line at a time.** Neither the PC nor the board holds the whole text in memory
  (`read_settings()`, `settings_to_text()`). Every line written fits `SETTINGS_LINE_CAPACITY`, and a
  longer line read isn't a setting, so it's skipped.

The file is written when the quick menu closes or the player leaves Home's Settings tab, if the
settings differ from the file's (`Frontend`, shared by the PC and the board). A new HDMI resolution
is written once the player keeps it ([hdmi_output.md](hdmi_output.md#720p)). `device.py`'s options
and the PC's command line override the file for the run, and are saved with the next change. Without
a card, the board uses the defaults. `mite_headless` doesn't read the file, so that tests don't
depend on it. The menus' selections aren't saved.


## SD card

`sd_card.cpp` drives the card over SPI, on the GPIOs that the board file gives. The
[Pico's setup page](setup/raspberry_pi_pico.md#sd-card) shows how to wire an SD card module.

* **SPI mode 3.** In mode 0, the chip's SPI controller pauses after each byte.
* **CRCs are checked both ways**, so that a bit flipped on the wire can't corrupt the filesystem's
  own structures, which no file's check covers.
* **8 clocks after each response**, as the spec requires. Without them, some older cards refuse most
  commands.
* **Reads are batched.** During an operation that only reads, consecutive sectors are read as one
  multi-block read, which stays open between FatFs's calls (`sd_card.hpp`). This avoids paying the
  card's latency on each sector.
* **Writes aren't waited for.** The card stores a sector while the CPU prepares the next one,
  instead of the CPU waiting. The card's status is checked before the next transfer or sync, so a
  failed write still makes the file's close fail.


## Filesystem

FatFs (`third_party/fatfs/`, configured by `ffconf.h`) reads FAT16, FAT32 and exFAT from the card's
first partition, with long names in UTF-8. `storage.cpp` mounts it at startup when the run uses the
card: when running standalone, in `device.py play`, or in `run --sd`. Paths always start from the
card root, and Home keeps track of the current folder path itself.

Saving stalls the game briefly. The sound runs dry meanwhile, and core 1 handles that.

FatFs's code runs from flash ([firmware.md](firmware.md#code-in-flash)). Its larger objects are
static, in `.cold_bss`: placed among the other globals, they moved the hot ones around and changed
the hot code. Saving a state and copying a ROM use core 0's 2 KiB stack the most, more than half of
it.


## ROM cache

ROMs run from flash, so Home first copies the ROM there from the card, showing `LOADING...`
meanwhile. `RomFolder` lists the card's files, and `rom_cache.cpp` does the rest.

* **Finding a ROM.** Home reads the file once for its CRC, then looks for an entry that holds the
  ROM as the emulator will load it, with the header that `nes20.db` gives it. So copies of a file
  share one entry, and a ROM that the emulator can't run takes no flash.
* **Copying.** FatFs runs from flash, which can't be read during a write. So a copy alternates: a
  chunk goes from the card into the cart RAM pool, then from there into flash.
* **Disk games.** An `.fds` file is cached as the same cart image that the PC makes of it, each side
  padded to 64 KiB during the copy. So its saves go to the same folder as on the PC. The BIOS goes
  to flash too, after the header database: when flash doesn't hold a known BIOS, Home copies
  `mite/bios/disksys.rom` there, importing it first if needed.
* **From the PC.** `device.py` uses the same cache. It passes the firmware the header page it would
  write. If the firmware finds no such entry, it reserves space and reports where. `device.py` then
  writes the entry after a rescue reset, and boots the board again. Either way, the firmware checks
  the ROM's CRC before running it.

### Layout

Each entry (`CachedRomHeader`) starts on a sector boundary with a header page, which ends with the
ROM's iNES header, so that the ROM is contiguous in flash. The rest of the ROM follows.

To find the entries, the firmware walks from the start of the cache, jumping over each entry's
extent and stepping over sectors without a valid header, which are free. Free sectors may hold old
data, so writers erase them first. An entry is written once, header last. So an interrupted write
leaves no valid header: the entries around it survive, and the next ROM goes to the same place.

The cache is a circular log. A new entry takes only the sectors it needs, right after the newest
entry, or at the cache's start if it doesn't fit before the end. It replaces the entries it
overlaps. So no space goes to waste whatever the mix of ROM sizes, and writes wear the flash evenly.
The oldest copy is evicted first, not the ROM played least recently, as tracking plays would take a
flash write each time a game starts.

### PSRAM

On a board with a PSRAM chip ([boards.md](boards.md#supported-boards)), Home copies the ROM there
instead, while it reads the file for its CRC. Loading then takes one read of the file instead of
two, and wears no flash. The chip loses its contents at power-off, so each load copies the ROM
again, which costs nothing beyond that one read. A ROM too large for the chip goes to the flash's
cache, which `device.py` always uses.
