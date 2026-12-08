#pragma once

#include <base/common.hpp>
#include <emu/frontend_emu.hpp>
#include <ui/menu_common.hpp>
#include <ui/settings.hpp>
#include <string_view>

namespace mite {

// What the frontend does after Home::update()
enum HomeAction : u8
{
    HOME_NONE,
    HOME_SAVE_SETTINGS, // the Settings tab was left, or the resolution kept: save them if they changed
    HOME_CHANGE_RESOLUTION, // switch the output to Home::output_resolution
    HOME_START_ROM, // Home::entry()
    HOME_OPEN_FOLDER, // Home::entry()
    HOME_PARENT_FOLDER, // B, in a folder with a parent (RomList::has_parent())
    HOME_RETURN_TO_BOOTLOADER, // B at the root, back to pico-bootLoader's menu (MITE_FEATURE_PICO_BOOTLOADER)
    HOME_LOAD_ENTRIES, // the view moved past the entries loaded: load Home::wanted_first() on
    HOME_START_PAIRING, // the Bluetooth pairing notice opened: search for a gamepad (MITE_FEATURE_BLUETOOTH)
    HOME_FORGET_PAIRINGS, // A with Start held, on BT PAIRING: forget all Bluetooth pairings
    HOME_STOP_PAIRING, // it closed
};

// As BluetoothPairing (bluetooth.hpp): from PAIRING_PAIRED on, about the gamepad that connected
enum PairingStep : u8
{
    PAIRING_OFF,
    PAIRING_SEARCHING,
    PAIRING_CONNECTING,
    PAIRING_PAIRED,
    PAIRING_CONNECTED, // paired before
    PAIRING_DISCONNECTED,
};

// Bluetooth as Home shows it (MITE_FEATURE_BLUETOOTH), from the frontend before each update
struct BluetoothStatus final
{
    bool on = false; // the wireless chip started
    bool storage = false; // the pairings can be kept
    PairingStep step = PAIRING_OFF;
    u8 connected = 0; // gamepads
    const char* name = ""; // the gamepad that connected, once known

    bool pairing_offered() const
    {
        return on && storage;
    }
};

// The kinds of entries in Home's list, in its order
enum RomEntryKind : u8
{
    ROM_ENTRY_ROM,
    ROM_ENTRY_FOLDER, // shown with a slash after its name
    ROM_ENTRY_RECENT, // the recently opened ROMs, a folder shown as its name only
};

// The entries Home lists, from the frontend: by kind, from the last, then each kind sorted by title
// ignoring case (except for a list of recently opened ROMs)
class RomList
{
public:
    virtual u32 count() const = 0;

    // The entries that title() and kind() can tell now, a run of those counted: Home asks for others
    // with HOME_LOAD_ENTRIES
    virtual u32 first_loaded() const = 0;
    virtual u32 loaded_count() const = 0;

    // As shown: a ROM's file name as rom_title() gives it, or a folder name
    virtual std::string_view title(u32 index) const = 0;

    virtual RomEntryKind kind(u32 index) const = 0;

    // Shown below the list with an entry focused: the folder listed ("/" for the root) or the entry's,
    // or the list's label without folders
    virtual std::string_view path(u32 focus) const = 0;

    // Whether B goes back to a parent folder
    virtual bool has_parent() const = 0;

protected:
    ~RomList() = default;
};

// A ROM's file name without ".nes" or ".fds" (in any case), as Home shows it
std::string_view rom_title(std::string_view file_name);

// Lines sharing their colors, as the background darkens a step at a time
inline constexpr u32 HOME_BAND_HEIGHT = 10;

// The screen with no game loaded, with tabs for the ROMs, the settings and About. It draws the whole
// picture as the emulator does, line by line, with its own colors (select_home_palette()).
class Home final
{
public:
    // shown below the version on About, if any
    const char* build_info = nullptr;
    // The output's, set at startup. The setting changes it on A or once it loses the focus, then a
    // notice in place of the tab asks whether to keep it: until A (HOME_SAVE_SETTINGS), or B or a few
    // seconds, which change it back.
    Resolution output_resolution = RESOLUTION_480P;
    BluetoothStatus bluetooth;

    // The ROMs tab first, the focus kept from before (on the game just quit), without a message
    void open(const RomList& roms);

    // Focuses an entry of the list, in the view's middle if it can be, among the entries loaded
    void focus(u32 index);

    // Past HOME_LOAD_ENTRIES: the entries the view wants, up to wanted_end() (excluded)
    u32 wanted_first() const
    {
        return wanted_first_;
    }

    u32 wanted_end() const;

    // Moves the view as wanted, as far as the entries now loaded allow
    void entries_loaded();

    // Shows an error (in red) or a status in place of the list's hints, until a button is pressed
    void show_error(const char* text);
    void show_status(const char* text);
    bool has_message() const
    {
        return message_[0] != '\0';
    }

    // Once per frame, with controller 1's buttons (as the NES reads them, before the flip). Changes the
    // settings as the Settings tab does.
    HomeAction update(u8 raw_buttons, Settings& settings);

    // The ROM to start or the folder to open
    u32 entry() const
    {
        return list_focus_;
    }

    // Line y of the picture, as indices into home_colors(y)
    void draw_line(u32 y, u8* pixels, const Settings& settings) const;

private:
    enum Tab : u8
    {
        TAB_ROMS,
        TAB_SETTINGS,
        TAB_ABOUT,
        TABS,
    };

    // In place of the tab
    enum Notice : u8
    {
        NOTICE_NONE,
        NOTICE_QUICK_MENU, // before the first game: how to open the quick menu
        NOTICE_KEEP_RESOLUTION,
        NOTICE_BT_PAIRING, // until B
    };

    const RomList* roms_ = nullptr;
    Tab tab_ = TAB_ROMS;
    Notice notice_ = NOTICE_NONE;
    u16 notice_frames_ = 0; // since the notice showed
    Resolution kept_resolution_ = RESOLUTION_480P; // to go back to, while asking whether to keep the new one
    u8 buttons_ = 0; // last update's
    u8 settings_focus_ = 0;
    u16 held_frames_ = 0; // the d-pad's, since pressed in Home (counting from 1)
    HomeAction deferred_ = HOME_NONE; // returned by the next update
    u32 list_focus_ = 0;
    u32 list_first_ = 0; // at the list's top
    u32 wanted_focus_ = 0;
    u32 wanted_first_ = 0;
    u16 slide_frames_ = 0; // since the focus last changed, for sliding a long name
    u16 hints_frames_ = 0; // since the hints' row last changed, for sliding a long path or message
    char message_[64] = "";
    Ramp message_ramp_ = RAMP_ERROR;

    // Keeps the focus and the view among the entries loaded
    void fit_view();

    // Returns the action from the next update, showing for a frame that Home waits, as the frontend
    // then blocks on it
    HomeAction defer(HomeAction action);
};

// The colors of line y, the same for each band of HOME_BAND_HEIGHT lines
ScanlineColors home_colors(u32 y);

// Gives Home the UI colors (past the NES ones), before it draws.
void select_home_palette();

} // namespace mite
