#include <ui/menu_common.hpp>
#include <cstdio>

namespace mite {

#if MITE_FEATURE_CRT_SIMULATION
bool crt_picture = false;
#endif

MITE_COLD u32 wrap_step(u32 value, u32 count, bool forward)
{
    return forward ? (value + 1 == count ? 0 : value + 1) : (value == 0 ? count - 1 : value - 1);
}

// Settings that don't apply to the outputs of the build, the picture or the selected audio output
MITE_COLD static bool setting_hidden(const Settings& settings, u32 setting)
{
    if (setting == SETTING_RESOLUTION) {
        return !MITE_FEATURE_HDMI_720P;
    }
    if (setting == SETTING_BT_PAIRING) {
        return !MITE_FEATURE_BLUETOOTH;
    }
    if (setting == SETTING_AUDIO_OUTPUT) {
        return (AUDIO_OUTPUTS_OFFERED & (AUDIO_OUTPUTS_OFFERED - 1)) == 0; // one at most
    }
    if (is_volume_setting(setting)) {
        return setting - SETTING_VOLUME_HDMI != settings.audio_output;
    }
#if MITE_FEATURE_COMPOSITE_VIDEO || MITE_FEATURE_LCD_VIDEO
    if (setting == SETTING_SCALING || setting == SETTING_SCANLINES) {
        return true;
    }
#endif
#if MITE_FEATURE_CRT_SIMULATION
    if (setting == SETTING_SCANLINES) {
        return true; // the board's alone: here, the CRT has them
    }
#endif
    if (setting == SETTING_PALETTE || setting == SETTING_SCALING) {
        return crt_picture;
    }
    if (setting == SETTING_CRT || setting == SETTING_CRT_COLORS) {
        return !crt_picture;
    }
    return false;
}

MITE_COLD bool setting_listed(const Settings& settings, u32 setting, bool quick_menu)
{
    const SettingEntry& entry = SETTING_ENTRIES[setting];
    return entry.label != nullptr && !setting_hidden(settings, setting) && !(quick_menu && entry.home_only);
}

MITE_COLD u32 step_setting(const Settings& settings, u32 setting, bool quick_menu, bool forward)
{
    do {
        setting = wrap_step(setting, SETTING_COUNT, forward);
    } while (!setting_listed(settings, setting, quick_menu));
    return setting;
}

MITE_COLD u32 focusable_setting(const Settings& settings, u32 setting, bool quick_menu)
{
    // the two settings of each picture are next to the other picture's, its colors then its shape
    u32 other = setting <= SETTING_CRT_COLORS ? setting ^ 1 : SETTING_SCALING + SETTING_CRT - setting;
    if (setting <= SETTING_CRT && setting != SETTING_RESOLUTION && setting_hidden(settings, setting) && !setting_hidden(settings, other)) {
        return other;
    }
    return setting_listed(settings, setting, quick_menu) ? setting : step_setting(settings, setting, quick_menu, true);
}

MITE_COLD u32 dpad_held_frames(u32 held_frames, u32 buttons, u32 pressed)
{
    u32 dpad = BUTTON_UP | BUTTON_DOWN | BUTTON_LEFT | BUTTON_RIGHT;
    return (pressed & dpad) != 0 ? 1 : (buttons & dpad) != 0 && held_frames != 0 ? min(held_frames + 1, (u32)0xFFFF)
                                                                                 : 0;
}

MITE_COLD bool autorepeat(u32 held_frames, u32 period, bool fast)
{
    if (held_frames <= 16) {
        return held_frames == 1;
    }
    return (fast && held_frames > 64) || held_frames % period == 0;
}

MITE_COLD bool change_setting(Settings& settings, u32 id, u32 buttons, u32 pressed, u32 held_frames)
{
    const SettingEntry& entry = SETTING_ENTRIES[id];
    // a value this build doesn't offer (from device.py) as the last it does
    u32 value = min(setting_value(settings, id), (u32)entry.max_value);
    u32 horizontal = buttons & (BUTTON_LEFT | BUTTON_RIGHT);
    u32 changed = value;
    if (id == SETTING_OVERCLOCK_LINES && (pressed & BUTTON_A) != 0) {
        changed = 0;
    } else if (entry.value_labels == nullptr && horizontal != 0 && autorepeat(held_frames, LIST_REPEAT_FRAMES, true)) {
        // a number stops at its ends
        bool up = (horizontal & BUTTON_RIGHT) != 0;
        changed = up ? min(value + 1, (u32)entry.max_value) : value - min(value, (u32)1);
    } else if (entry.value_labels != nullptr && (pressed & horizontal) != 0) {
        do {
            changed = wrap_step(changed, entry.max_value + 1, (pressed & BUTTON_RIGHT) != 0);
        } while (!setting_value_offered(id, changed));
    }
    if (changed == value) {
        return false;
    }
    set_setting_value(settings, id, changed);
    return true;
}

MITE_COLD const char* setting_text(const Settings& settings, u32 id, char (&buffer)[SETTING_TEXT_CAPACITY])
{
    const SettingEntry& entry = SETTING_ENTRIES[id];
    u32 value = min(setting_value(settings, id), (u32)entry.max_value);
    if (entry.value_labels != nullptr) {
        return entry.value_labels[value];
    }
    if (value == 0) {
        return is_volume_setting(id) ? "OFF" : "0";
    }
    if (is_volume_setting(id)) {
        snprintf(buffer, sizeof(buffer), "%u%%", (uint)value);
    } else {
        // with the extra CPU time
        snprintf(buffer, sizeof(buffer), "%u (+%u%%)", (uint)(u16)value, (uint)(u16)((value * 100 + 131) / 262));
    }
    return buffer;
}

} // namespace mite
