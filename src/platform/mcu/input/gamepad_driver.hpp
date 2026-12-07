#pragma once

#include <base/common.hpp>
#include <platform/mcu/input/gamepad.hpp>
#include <bit>

namespace mite {

// For the gamepad drivers, of HID gamepads (gamepad_hid.cpp) and Xbox gamepads (gamepad_xbox.cpp),
// which keep their gamepads by slot.

// The first free slot, GAMEPAD_SLOTS if none
u32 gamepad_free_slot();

// The slot for a gamepad connecting now: a free one, else the oldest player's, whose gamepad is
// dropped for it (*_drop() of the drivers), as the newest wins
u32 gamepad_claim_slot();

// For gamepad_claim_slot(): the drivers forget the slot's gamepad, if theirs. A Bluetooth gamepad is
// disconnected, a USB one ignored until plugged in again.
void hid_drop(u32 slot);
void xbox_drop(u32 slot);
void bluetooth_drop(u32 slot);

// USB vendor IDs, which Bluetooth gamepads give too
inline constexpr u16 VENDOR_MICROSOFT = 0x045E;
inline constexpr u16 VENDOR_SONY = 0x054C;

// Not a USB address: a Bluetooth gamepad (bluetooth.hpp)
inline constexpr u8 BLUETOOTH_ADDRESS = 0x80;

// Takes the device as the gamepad of the slot claimed, and polls a USB device's IN endpoints every 2 ms
// from now on.
void gamepad_connect(u32 slot, u8 address);

void gamepad_disconnect(u32 slot);

// The player of a slot's gamepad (see gamepad.hpp), GAMEPAD_SLOTS if none
u32 gamepad_player(u32 slot);

// After the players moved up: the Xbox 360 gamepads show their new player (gamepad_xbox.cpp)
void xbox_show_players();

void gamepad_report(u32 slot, const GamepadState& state);

// Makes the next gamepad_update() run the pending work of the drivers (safe in an IRQ)
void gamepad_wake();

// The GamepadState buttons of a report's button bits, masks[n] for bit n
inline u32 gamepad_buttons(u32 bits, const u32* masks)
{
    u32 buttons = 0;
    for (; bits != 0; bits &= bits - 1) { // clears the lowest set bit
        buttons |= masks[std::countr_zero(bits)]; // index of the lowest set bit
    }
    return buttons;
}

} // namespace mite
