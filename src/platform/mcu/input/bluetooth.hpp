#pragma once

#include <base/common.hpp>

namespace mite {

// Bluetooth gamepads (MITE_FEATURE_BLUETOOTH, boards with a wireless chip), in the USB gamepad slots
// (gamepad.hpp). A gamepad bonds with one host at a time, so they pair only when asked. The pairings
// are kept on the SD card (BLUETOOTH_PAIRINGS_DIR).

// Starts the wireless chip, blocking until it's ready, unless its firmware is missing from flash. With
// storage, reads the pairings and allows pairing.
void bluetooth_start(bool storage);

// Passes what the chip sent to the stack and runs its timers. gamepad_update() calls it when a poll is
// due, and when the game latches the controllers.
void bluetooth_update(bool latch);

// Whether the wireless chip started
bool bluetooth_on();

u32 bluetooth_gamepad_count();

enum BluetoothPairing : u8
{
    BLUETOOTH_PAIRING_OFF,
    BLUETOOTH_PAIRING_SEARCHING, // for a gamepad in pairing mode
    BLUETOOTH_PAIRING_CONNECTING, // to the gamepad found, which pairs it
    // Then, until stopped, the gamepad that connected (bluetooth_pairing_name()):
    BLUETOOTH_PAIRING_PAIRED, // just paired
    BLUETOOTH_PAIRING_CONNECTED, // paired before
    BLUETOOTH_PAIRING_DISCONNECTED, // since
};

// Searches for a gamepad in pairing mode and pairs the first found, or waits for one paired before to
// connect. Stopping lets a gamepad still connecting finish pairing.
void bluetooth_start_pairing();
void bluetooth_stop_pairing();
// Connected gamepads stay connected until they turn off
void bluetooth_forget_pairings();
BluetoothPairing bluetooth_pairing();

// The name of the gamepad that connected while pairing, once known, else ""
const char* bluetooth_pairing_name();

} // namespace mite
