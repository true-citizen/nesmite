#include <platform/common/frontend.hpp>
#include <base/log.hpp>
#include <emu/emu.hpp>

namespace mite {

MITE_COLD bool Frontend::load_settings()
{
    saved_settings_ = DEFAULT_SETTINGS;
    settings_read_failed_ = storage && read_failed(read_settings(saved_settings_));
    settings = saved_settings_;
    return !settings_read_failed_;
}

MITE_COLD void Frontend::save_settings()
{
    if (!storage || settings_read_failed_ || settings == saved_settings_) {
        return;
    }
    FileWriter file(SETTINGS_PATH);
    settings_to_text(settings, file);
    if (file.close() == IO_OK) {
        saved_settings_ = settings;
    }
}

MITE_COLD void Frontend::use_settings()
{
    apply_settings(settings);
}

MITE_COLD void Frontend::power_on()
{
    if (storage) {
        battery.load(rom_id);
    }
    emu_hard_reset();
}

MITE_COLD const char* Frontend::start_game()
{
    if (auto initialized = emu_initialize(); !initialized) {
        MITE_LOGE("Couldn't start the game: %s", initialized.error());
        return initialized.error();
    }
    power_on();
    // once started, so that a failure leaves Home's picture as it is (the crop)
    use_settings();
    in_home = false;
    menu.reset();
    return nullptr;
}

MITE_COLD void Frontend::show_home()
{
    if (!in_home) {
        battery.save();
        emu_deinitialize();
    }
    in_home = true;
    select_home_palette();
    if (storage) {
        folder.show(home, home_memory, RECENT_PATH);
    } else {
        home.open(folder); // never listed: empty
    }
}

MITE_COLD bool Frontend::run_home(u8 buttons)
{
    HomeAction action = home.update(buttons, settings);
    if (action == HOME_SAVE_SETTINGS) {
        save_settings();
    }
    if (action == HOME_CHANGE_RESOLUTION) {
        change_resolution(home.output_resolution);
    }
    if (action == HOME_RETURN_TO_BOOTLOADER) {
        return_to_bootloader();
    }
    if (action == HOME_PAIR_BLUETOOTH || action == HOME_STOP_PAIRING) {
        pair_bluetooth(action == HOME_PAIR_BLUETOOTH);
    }
    if (action == HOME_FORGET_PAIRINGS) {
        forget_bluetooth_pairings();
    }
    if (action == HOME_OPEN_FOLDER || action == HOME_PARENT_FOLDER || action == HOME_LOAD_ENTRIES) {
        folder.browse(home, action);
    }
    if (action != HOME_START_ROM) {
        return false;
    }
    save_settings(); // the quick menu's notice was seen
    const char* error = load_entry(home.entry());
    if (error == nullptr) {
        error = start_game();
    }
    if (error == nullptr) {
        // the buttons held stay hidden from the game until released
        shortcuts.hide_held(buttons);
        return true;
    }
    show_home(); // the list again, as the game or its loading took its memory
    home.show_error(error);
    return false;
}

MITE_COLD void Frontend::open_menu(u8 speed, u8 max_speed)
{
    SaveSlots slots = storage ? list_save_slots(rom_id) : SaveSlots{};
    menu.open(storage, slots.used, slots.newest, speed, max_speed, emu_disk_side_count(), emu_disk_side(), settings);
    settings_changed_ = false;
}

MITE_COLD MenuAction Frontend::run_menu(u8 buttons)
{
    auto slot_done = [&](const char* error) {
        if (error == nullptr) {
            wait_for_blank();
        }
        menu.slot_done(error);
    };

    MenuAction action = menu.update(buttons, settings);
    switch (action) {
    case MENU_SETTINGS_CHANGED:
        use_settings();
        settings_changed_ = true;
        break;
    case MENU_SAVE_STATE: {
        // dated after the other slots, to be found as the newest on storage without a clock
        SaveSlots slots = list_save_slots(rom_id);
        slot_done(save_state(save_slot_path(rom_id, menu.slot() + 1).text, slots.used != 0 ? slots.newest_timestamp : INT64_MIN));
        break;
    }
    case MENU_LOAD_STATE:
        slot_done(load_state(save_slot_path(rom_id, menu.slot() + 1).text));
        break;
    case MENU_INSERT_DISK:
        emu_insert_disk(menu.disk_side());
        break;
    case MENU_RESET:
        emu_soft_reset();
        break;
    default:
        break;
    }
    if (!menu.is_open()) {
        menu_closed(buttons);
    }
    return action;
}

MITE_COLD void Frontend::menu_closed(u8 buttons)
{
    shortcuts.hide_held(buttons);
    if (settings_changed_) {
        save_settings();
    }
}

MITE_COLD void Frontend::quick_save()
{
    if (const char* error = storage ? save_state(quick_save_path(rom_id).text, INT64_MIN) : nullptr) {
        menu.toast(error);
    }
}

MITE_COLD void Frontend::quick_load()
{
    if (const char* error = storage ? load_state(quick_save_path(rom_id).text) : nullptr) {
        menu.toast(error);
    }
}

MITE_NEVER_INLINE bool Frontend::odd_frames_skip_dot() const
{
    return in_home || emu_odd_frames_skip_dot();
}

MITE_COLD const char* Frontend::save_state(const char* path, s64 date_after)
{
    const char* error = save_state_file(path, date_after);
    battery.save();
    return error;
}

// A state found corrupt once partly loaded resets the console, with the battery RAM partly loaded too:
// it starts again from the file (the game's unsaved changes are lost either way).
MITE_COLD const char* Frontend::load_state(const char* path)
{
    u32 battery_hash = BatterySave::ram_hash();
    const char* error = load_state_file(path);
    if (error != nullptr && BatterySave::ram_hash() != battery_hash) {
        power_on();
    }
    return error;
}

} // namespace mite
