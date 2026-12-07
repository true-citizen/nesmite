#pragma once

#include <base/common.hpp>
#include <base/span.hpp>
#include <platform/common/storage/io.hpp>
#include <ui/settings.hpp>

namespace mite {

// What the frontends keep, from the storage root: the current folder on the PC, the SD card root on
// the board (see io.hpp).

inline constexpr const char* DATA_DIR = "mite"; // which holds the files below

inline constexpr const char* SETTINGS_PATH = "mite/settings.cfg"; // settings_to_text()

// Reads SETTINGS_PATH a line at a time, into the settings or the defaults (without the file, or if it
// couldn't be read or is of another format)
IOResult read_settings(Settings& settings);

// The Bluetooth pairings of a board, "<its Bluetooth address>.mbp" (bluetooth.cpp)
inline constexpr const char* BLUETOOTH_PAIRINGS_DIR = "mite/bt";

// The ROMs recently opened from Home's list (see RomFolder)
inline constexpr const char* RECENT_PATH = "mite/recent.txt";

// A game's saves share a folder, "mite/store/<crc>/", keyed by the RomId of its ROM, so renaming
// or moving the ROM, or another header, keeps them.
inline constexpr const char* SAVE_DATA_DIR = "mite/store";

// Identifies a ROM file: the CRC-32 of the ROM after its iNES header (as ROM databases list it)
struct RomId final
{
    u32 crc;
};

struct SavePath final
{
    char text[48];
};

// The toasts of failed saves and loads, e.g. "COULDN'T LOAD: I/O ERROR", for a reason such as IO_ERROR_REASON
// or emu_load_state()'s error. The text lasts until the next call.
inline constexpr const char* IO_ERROR_REASON = "I/O ERROR";
const char* save_failure(const char* reason);
const char* load_failure(const char* reason);

// The emulator's state in a file (emu_save_state()), written as FileWriter does, dated after
// date_after (FileWriter::date_after()) unless INT64_MIN. Returns the toast of a failure, or nullptr.
const char* save_state_file(const char* path, s64 date_after);

// Loads the emulator's state from a file (emu_load_state()). Returns the toast of a failure, or
// nullptr (also without the file).
const char* load_state_file(const char* path);

// The path of the game's quick save state
SavePath quick_save_path(RomId id);

// The path of one of the menu's save slots, numbered from 1
SavePath save_slot_path(RomId id, u32 slot);

// The game's menu slots with a save state
struct SaveSlots final
{
    u32 used; // a bit per slot (slot 1 in bit 0)
    u32 newest; // the slot written last, from 0 (0 without any)
    s64 newest_timestamp; // its FolderEntry::timestamp (INT64_MIN without any)
};

SaveSlots list_save_slots(RomId id);

// The cart battery RAM (emu_battery_ram()) in the game's folder, raw as other emulators keep it,
// and written only if it changed since read or written. Without a battery, or until loaded, it does
// nothing.
class BatterySave final
{
public:
    // Reads it between emu_initialize() and emu_hard_reset(), or zeros without a file. A file that
    // couldn't be read, or of another size, is left alone: it isn't written over.
    void load(RomId id);

    // Writes it if it changed.
    void save();

    // Of the RAM, as the file would hold it
    static u32 ram_hash();

private:
    SavePath path_;
    u32 hash_; // of the file
    bool writable_ = false;
};

// The ROM's .sav: cart battery RAM as some ROMs come with it and other emulators keep it, beside
// the ROM and named after it. Kid Dracula (Castlevania Anniversary Collection) ships its screen
// data in one.
// Not for a disk.

// Before emu_initialize(), for a game without a battery.sav: copies its ROM's .sav there if of the
// size the cart's battery keeps. rom holds the ROM, or its header at least. scratch takes that size,
// and the .sav's path (a few bytes longer than rom_path).
void import_rom_sav(RomId id, Span<const byte> rom, const char* rom_path, Span<byte> scratch);

// Writes the ROM's .sav path to out: rom_path with ".sav" for its extension, in up to
// strlen(rom_path) + 5 bytes
void rom_sav_path(const char* rom_path, char* out);

// The RomId of a ROM file
RomId rom_id(Span<const byte> rom);

} // namespace mite
