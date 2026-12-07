#pragma once

#include <emu/cart.hpp>
#include <platform/mcu/storage/flash.hpp>
#include <pico.h>

namespace mite {

// The flash, from its start (or after pico-bootLoader's 512 KiB, MITE_PICO_BOOTLOADER): the loader
// (8 KiB, loader.cpp), the firmware's cold code (184 KiB, ld/code_in_flash/), the installed firmware
// (192 KiB), the ROM header DB (nes20_db.hpp, with room to grow), the FDS BIOS (fds.hpp), and up to
// the end, the ROM cache (rom_cache.hpp). scripts/device.py mirrors the layout.
inline constexpr u32 FLASH_START = XIP_BASE + MITE_FLASH_OFFSET;
inline constexpr u32 COLD_TEXT_BASE = FLASH_START + 0x2000;
inline constexpr u32 IMAGE_BASE = FLASH_START + 0x30000;
inline constexpr u32 IMAGE_SIZE = 192 * 1024;
inline constexpr u32 NES20_DB_BASE = IMAGE_BASE + IMAGE_SIZE;
inline constexpr u32 NES20_DB_SIZE = 128 * 1024;
inline constexpr u32 FDS_BIOS_BASE = NES20_DB_BASE + NES20_DB_SIZE;
inline constexpr u32 ROM_CACHE_BASE = FDS_BIOS_BASE + FDS_BIOS_SIZE;

// The installed firmware, which the loader copies to SRAM and starts at power-up: a header page,
// written last, then the segments' data, each padded to whole words.
inline constexpr u32 IMAGE_MAGIC = 0x49464D4E; // "NMFI"

struct ImageSegment final
{
    u32 addr;
    u32 size;
};

struct ImageHeader final
{
    u32 magic;
    u32 check; // CRC-32 of the rest of the page and the segments' data
    u32 data_size;
    u32 entry; // RP2040: where the firmware starts
    u32 ram_image_size; // RP2350: of the RAM image at SRAM_BASE, which the bootrom starts
    u32 cold_text_size; // the cold code the firmware runs from flash, and its CRC-32
    u32 cold_text_crc;
    u32 segment_count;
    ImageSegment segments[(PAGE_SIZE - 8 * 4) / sizeof(ImageSegment)];
};
static_assert(sizeof(ImageHeader) == PAGE_SIZE);

#if MITE_FEATURE_BLUETOOTH
// The wireless chip firmware (cyw43_hci.cpp), in the 256 KiB below the SDK board flash end, or
// below what another program keeps there (FLASH_RESERVED_END): a header page, written last, then the
// firmware, linked there (ld/code_in_flash/). The ROM cache ends below it.
inline constexpr u32 WIRELESS_FIRMWARE_BASE = MITE_WIRELESS_FIRMWARE_BASE;
inline constexpr u32 WIRELESS_FIRMWARE_MAGIC = 0x46574D4E; // "NMWF"

struct WirelessFirmwareHeader final
{
    u32 magic;
    u32 size;
    u32 crc; // CRC-32 of the firmware
};
#endif

// In watchdog scratch[0], for the firmware the loader starts. device.py sets HOST_MAGIC before
// starting it, for the firmware to wait for the host. Otherwise, the loader sets STANDALONE_MAGIC:
// the firmware runs on its own.
inline constexpr u32 HOST_MAGIC = 0x52484D4E; // "NMHR"
inline constexpr u32 STANDALONE_MAGIC = 0x42534D4E; // "NMSB"

} // namespace mite
