#pragma once

#include <base/common.hpp>
#include <base/span.hpp>
#include <platform/common/input/gamepad_input.hpp>
#include <platform/common/storage/data_files.hpp>
#include <platform/common/storage/rom_folder.hpp>
#include <ui/home.hpp>
#include <ui/menu.hpp>
#include <ui/settings.hpp>

namespace mite {

// What the frontends people play on (the board's and the SDL window) share around the emulator: the
// settings and their file, the game's saves, Home with the ROMs in storage, and the quick menu. A
// frontend derives from it, and adds what its output needs to the virtual functions.
class Frontend
{
public:
    Settings settings;
    Menu menu;
    Home home;
    RomFolder folder; // Home's
    BatterySave battery; // written when the game closes or a state is saved
    StartShortcuts shortcuts;
    RomId rom_id; // the game's, which keys its saves
    bool storage = false; // set before load_settings(): without it, nothing is read or written
    bool in_home = true; // with no game loaded
    Span<byte> home_memory; // lent to Home's list (RomFolder::show())

    // The settings file, or the defaults (also if it couldn't be read: returns false, and the file is
    // left alone). Options given to the frontend may then change the settings, which are only saved
    // once changed in the menus.
    bool load_settings();

    // To the file, if they differ from its own
    void save_settings();

    // Applies the settings to the emulator.
    virtual void use_settings();

    // Turns the console on with the battery RAM from the game's file
    void power_on();

    // Starts the ROM the frontend loaded (frontend_get_rom_data()), whose saves rom_id keys. Returns
    // nullptr, or why it failed (also logged).
    virtual const char* start_game();

    // Closes the game, if any, and shows Home.
    virtual void show_home();

    // A frame of Home, with controller 1's buttons. Returns whether it started a game: else the
    // frontend draws Home.
    bool run_home(u8 buttons);

    // Opens the quick menu over the game, at the speed shown (0 for half, see MAX_SPEED).
    void open_menu(u8 speed, u8 max_speed);

    // A frame with the menu open, with controller 1's buttons. Does what the menu asked for but the
    // speed and quitting, which are left to the frontend with the action returned.
    MenuAction run_menu(u8 buttons);

    // Once the menu closed: the buttons held stay hidden from the game until released.
    void menu_closed(u8 buttons);

    // The Start shortcuts' quick save and load, toasting a failure
    void quick_save();
    void quick_load();

    // Whether the picture's odd frames skip a dot, for the composite color pattern: as the game
    // has them (emu_odd_frames_skip_dot()), and in Home as most games do
    bool odd_frames_skip_dot() const;

protected:
    ~Frontend() = default;

    // Loads the ROM of Home's entry, as start_game() takes it, and keeps it as recently opened.
    // Returns nullptr, or why it failed.
    virtual const char* load_entry(u32 index) = 0;

    // Before the menu closes after a slot was saved or loaded: the board waits for its output's
    // vertical blank, which the card's access may have outlasted.
    virtual void wait_for_blank()
    {
    }

    // HOME_CHANGE_RESOLUTION, between Home's frames
    virtual void change_resolution(Resolution)
    {
    }

    // HOME_RETURN_TO_BOOTLOADER
    virtual void return_to_bootloader()
    {
    }

    // HOME_PAIR_BLUETOOTH (on) and HOME_STOP_PAIRING
    virtual void pair_bluetooth(bool)
    {
    }

    // HOME_FORGET_PAIRINGS
    virtual void forget_bluetooth_pairings()
    {
    }

private:
    Settings saved_settings_; // as in the file, or the defaults
    bool settings_read_failed_ = false; // then the file is left alone
    bool settings_changed_ = false; // in the menu since it opened

    // These return the toast of a failure, or nullptr.
    const char* save_state(const char* path, s64 date_after);
    const char* load_state(const char* path);
};

} // namespace mite
