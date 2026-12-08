# TinyUSB

Ha Thach's TinyUSB (<https://github.com/hathach/tinyusb>, license in `LICENSE`), from its master
branch, unmodified. Unlike the Pico SDK's bundled copy, it changes only when we update it.

Only what the firmware's build reads is kept: `src/` with the Raspberry Pi drivers alone, and the
CMake files the Pico SDK includes from `hw/bsp/` for its own board (`scripts/update_tinyusb.sh` has
the list).

Commit: `0b507f741f49849001cbf55520299ad031ce188a`

## Updating

`scripts/update_tinyusb.sh [commit]` replaces these files and lists upstream's commits since the
current one. `scripts/compare_firmware.py` compares the firmware with the previous commit's
(`scripts/build_reference.sh`). What depends on TinyUSB's internals:

* `src/platform/pico/ld/tinyusb_cold_text.incl` moves TinyUSB's setup code to flash
  by function name: `tools/pico/check_linker_lists.py` fails the build if a name matches nothing.
* Code marked to run from RAM must land in `.text_time_critical`, not `.data`.
* A new weak callback (`TU_ATTR_WEAK`) runs its default unless we implement it.
