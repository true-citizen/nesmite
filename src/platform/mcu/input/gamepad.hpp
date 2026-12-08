#pragma once

#include <base/common.hpp>
#include <platform/common/input/gamepad_input.hpp>
#include <cstdint>

namespace mite {

// USB gamepads on the USB port, or the PIO-USB port (MITE_PIO_USB), directly or through a hub: any
// HID gamepad, or an Xbox 360, One or Series one (see gamepad_driver.hpp), read in full
// (GamepadState), and Bluetooth gamepads (bluetooth.hpp). The players are numbered in the order their
// gamepads connected: when one disconnects, those after it move up.

inline constexpr u32 GAMEPAD_SLOTS = 2;

// With storage, Bluetooth gamepads may pair (bluetooth_start())
void gamepad_start(bool storage);

// Handles the pending USB events, taking the gamepads' reports and asking for the next ones: call it
// often, as the gamepads aren't polled in between. With latch, when the game latches the controllers:
// the Bluetooth gamepad reports are then taken at once.
void gamepad_update(bool latch);

// Runs TinyUSB's timed work (the waits while a device connects, timeouts): call it once per frame.
void gamepad_update_timers();

bool gamepad_connected(u32 player);

// All 0 without a gamepad
const GamepadState& gamepad_state(u32 player);

// Deconfigures the gamepads, so they work again next time without being replugged.
void gamepad_stop();

} // namespace mite
