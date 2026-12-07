#include <platform/mcu/input/hid_report.hpp>
#include <base/min_max.hpp>
#include <platform/mcu/input/gamepad_driver.hpp>

namespace mite {

// HID usages, with the usage page in the high half
static constexpr u32 USAGE_JOYSTICK = 0x10004;
static constexpr u32 USAGE_GAMEPAD = 0x10005;
static constexpr u32 USAGE_HAT = 0x10039;
static constexpr u32 USAGE_BUTTON = 0x90000; // + its number
static constexpr u32 USAGE_BACK = 0xC0224; // AC Back, Select on some gamepads
static constexpr u32 MAX_USAGES = 16;

// Left X and Y, right X and Y
static constexpr u32 STICK_USAGES[4] = {0x10030, 0x10031, 0x10032, 0x10035}; // X, Y, Z, Rz

// The GamepadState buttons of HID buttons 1 to HID_BUTTONS, 0 for none
static constexpr u32 HID_BUTTONS = 15;
static constexpr u32 SNES_BUTTON_MASKS[HID_BUTTONS] = {GAMEPAD_NORTH, GAMEPAD_EAST, GAMEPAD_SOUTH, GAMEPAD_WEST,
    GAMEPAD_L1, GAMEPAD_R1, GAMEPAD_L2, GAMEPAD_R2, GAMEPAD_SELECT, GAMEPAD_START, GAMEPAD_L3, GAMEPAD_R3, GAMEPAD_HOME};
static constexpr u32 SONY_BUTTON_MASKS[HID_BUTTONS] = {GAMEPAD_WEST, GAMEPAD_SOUTH, GAMEPAD_EAST, GAMEPAD_NORTH,
    GAMEPAD_L1, GAMEPAD_R1, GAMEPAD_L2, GAMEPAD_R2, GAMEPAD_SELECT, GAMEPAD_START, GAMEPAD_L3, GAMEPAD_R3, GAMEPAD_HOME,
    GAMEPAD_TOUCH};
// Over Bluetooth. View is button 11 on firmware 5.x, a Back key on 4.8.
static constexpr u32 XBOX_BUTTON_MASKS[HID_BUTTONS] = {GAMEPAD_SOUTH, GAMEPAD_EAST, 0, GAMEPAD_WEST, GAMEPAD_NORTH, 0,
    GAMEPAD_L1, GAMEPAD_R1, 0, 0, GAMEPAD_SELECT, GAMEPAD_START, GAMEPAD_HOME, GAMEPAD_L3, GAMEPAD_R3};

// Read through a 32-bit window
static constexpr u32 MAX_FIELD_BITS = 24;

MITE_COLD bool hid_find_layout(const u8* desc, u32 length, u16 vid, HidLayout& layout)
{
    layout = {};
    layout.button_masks = vid == VENDOR_SONY ? SONY_BUTTON_MASKS : vid == VENDOR_MICROSOFT ? XBOX_BUTTON_MASKS
                                                                                           : SNES_BUTTON_MASKS;
    bool found = false;
    u32 usage_page = 0;
    s32 logical_min = 0;
    s32 logical_max = 0;
    u32 report_size = 0;
    u32 report_count = 0;
    u8 report_id = 0;
    u32 bit = 0; // of the next input value, in the current report
    u32 usages[MAX_USAGES];
    u32 usage_count = 0;
    u32 usage_min = 0;
    u32 usage_max = 0;
    u32 depth = 0; // of collections
    bool in_gamepad = false;

    // Of the main item's n-th value, the last usage repeating
    auto usage_of = [&](u32 n) {
        if (usage_count != 0) {
            return usages[n < usage_count ? n : usage_count - 1];
        }
        return usage_min + n <= usage_max ? usage_min + n : 0;
    };
    // Records a stick, the hat, the next button or Back, unless already found
    auto take = [&](u32 usage, u32 at) {
        if (usage == USAGE_BACK) {
            if (layout.back.size != 0 || report_size != 1) {
                return false;
            }
            layout.back = {(u16)at, 1};
            return true;
        }
        HidAxis* axis = usage == USAGE_HAT ? &layout.hat : nullptr;
        for (u32 s = 0; s < 4; s++) {
            if (usage == STICK_USAGES[s]) {
                axis = &layout.sticks[s];
            }
        }
        if (axis) {
            u32 range = (u32)logical_max - (u32)logical_min;
            if (axis->field.size != 0 || range == 0 || range >= 1u << MAX_FIELD_BITS) {
                return false;
            }
            *axis = {{(u16)at, (u8)report_size}, logical_min, range, (1u << 24) / (range + 1)};
            return true;
        }
        u32 button = usage - USAGE_BUTTON; // its number
        if (button - 1 >= HID_BUTTONS || button != layout.buttons.size + 1u || report_size != 1) {
            return false;
        }
        if (button == 1) {
            layout.buttons.bit = (u16)at;
        }
        if (at != layout.buttons.bit + button - 1) {
            return false;
        }
        layout.buttons.size = (u8)button;
        return true;
    };

    for (u32 i = 0; i < length;) {
        u8 prefix = desc[i++];
        if (prefix == 0xFE) { // long item
            i += 2 + (i < length ? desc[i] : 0);
            continue;
        }
        u32 size = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (length - i < size) {
            break;
        }
        u32 value = 0;
        for (u32 b = 0; b < size; b++) {
            value |= (u32)desc[i + b] << (8 * b);
        }
        i += size;
        s32 signed_value = size == 0 ? 0 : (s32)(value << (32 - 8 * size)) >> (32 - 8 * size);
        u32 usage = size == 4 ? value : (usage_page << 16) | value;

        switch (prefix & 0xFC) {
        case 0x04: // Usage Page
            usage_page = value;
            break;
        case 0x14: // Logical Minimum
            logical_min = signed_value;
            break;
        case 0x24: // Logical Maximum, often unsigned
            logical_max = signed_value < logical_min ? (s32)value : signed_value;
            break;
        case 0x74: // Report Size
            report_size = value;
            break;
        case 0x84: // Report ID
            report_id = (u8)value;
            bit = 0;
            break;
        case 0x94: // Report Count
            report_count = value;
            break;
        case 0x08: // Usage
            if (usage_count < MAX_USAGES) {
                usages[usage_count++] = usage;
            }
            break;
        case 0x18: // Usage Minimum
            usage_min = usage;
            break;
        case 0x28: // Usage Maximum
            usage_max = usage;
            break;
        case 0xA0: // Collection
            if (depth++ == 0 && value == 1) { // application
                in_gamepad = usage_count != 0 && (usages[0] == USAGE_JOYSTICK || usages[0] == USAGE_GAMEPAD);
            }
            break;
        case 0xC0: // End Collection
            if (depth != 0 && --depth == 0) {
                in_gamepad = false;
            }
            break;
        case 0x80: // Input
            // variables, not constants (padding) or arrays
            if (in_gamepad && (value & 3) == 2 && (!found || report_id == layout.report_id) && report_size <= MAX_FIELD_BITS) {
                for (u32 n = 0; n < report_count; n++) {
                    if (take(usage_of(n), bit + n * report_size)) {
                        layout.report_id = report_id;
                        found = true;
                    }
                }
            }
            bit += report_size * report_count;
            break;
        }
        if ((prefix & 0x0C) == 0) { // main items end the local ones
            usage_count = 0;
            usage_min = 0;
            usage_max = 0;
        }
    }

    return found;
}

bool hid_read_report(const HidLayout& layout, const u8* report, u32 length, GamepadState& state)
{
    if (layout.report_id != 0) {
        if (length == 0 || report[0] != layout.report_id) {
            return false;
        }
        report++;
        length--;
    }

    auto read = [&](const HidField& field) {
        u32 byte = field.bit / 8;
        u32 shift = field.bit % 8;
        u32 window = 0;
        for (u32 i = 0; i * 8 < shift + field.size && byte + i < length; i++) {
            window |= (u32)report[byte + i] << (8 * i);
        }
        return (window >> shift) & ((1u << field.size) - 1);
    };
    // From the minimum
    auto offset = [&](const HidAxis& axis) {
        u32 value = read(axis.field);
        if (axis.min < 0) {
            u32 unused = 32 - axis.field.size;
            value = (u32)((s32)(value << unused) >> unused);
        }
        return value - (u32)axis.min;
    };
    auto stick = [&](const HidAxis& axis) {
        if (axis.field.size == 0) {
            return (s8)0;
        }
        return (s8)(((min(offset(axis), axis.range) * axis.scale) >> 16) - 128);
    };

    u32 buttons = gamepad_buttons(read(layout.buttons), layout.button_masks) | (read(layout.back) != 0 ? GAMEPAD_SELECT : 0);
    if (layout.hat.field.size != 0) {
        // clockwise from up, 4 or 8 positions, others (usually past the maximum) centered
        static constexpr u32 HAT_DIRECTIONS[8] = {GAMEPAD_UP, GAMEPAD_UP | GAMEPAD_RIGHT, GAMEPAD_RIGHT,
            GAMEPAD_DOWN | GAMEPAD_RIGHT, GAMEPAD_DOWN, GAMEPAD_DOWN | GAMEPAD_LEFT, GAMEPAD_LEFT, GAMEPAD_UP | GAMEPAD_LEFT};
        u32 positions = layout.hat.range + 1;
        u32 position = offset(layout.hat);
        buttons |= position < positions && positions <= 8 ? HAT_DIRECTIONS[position * 8 / positions] : 0;
    }
    state = {buttons, stick(layout.sticks[0]), stick(layout.sticks[1]), stick(layout.sticks[2]), stick(layout.sticks[3])};
    return true;
}

} // namespace mite
