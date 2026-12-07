#pragma once

#include <platform/mcu/input/gamepad.hpp>

namespace mite {

// Reading the reports of HID gamepads, from USB (gamepad_hid.cpp) or Bluetooth (bluetooth.cpp)

// A value in the input report
struct HidField final
{
    u16 bit; // after the report ID
    u8 size; // 0 if absent
};

struct HidAxis final
{
    HidField field;
    s32 min;
    u32 range; // max - min
    u32 scale; // to 0-255, as 2^24 / (range + 1)
};

// Where a gamepad's input report holds its values
struct HidLayout final
{
    HidAxis sticks[4];
    HidAxis hat;
    HidField buttons; // HID buttons 1 to size, in consecutive bits
    HidField back; // a Back key, as Select
    const u32* button_masks;
    u8 report_id; // 0 if the reports have none
};

// The values of the report descriptor's first input report that has any, in a joystick or gamepad
// collection. False if none. Sony and Microsoft gamepads (by USB vendor) number their buttons their
// own way, and a Back key reads as Select.
bool hid_find_layout(const u8* desc, u32 length, u16 vid, HidLayout& layout);

// The state an input report holds, false if it's another report
bool hid_read_report(const HidLayout& layout, const u8* report, u32 length, GamepadState& state);

} // namespace mite
