#pragma once

#include <base/common.hpp>
#include <hci_transport.h>

namespace mite {

// The BTstack HCI transport to the CYW43 Bluetooth core, over the shared bus that the SDK driver
// sets up. Polled: without the SDK interrupt and sleep handling, which stall core 0.

// Sets up the driver, if the chip firmware is in flash. The chip starts when BTstack opens the
// transport.
bool cyw43_hci_start();
const hci_transport_t* cyw43_hci_transport();
// Hands BTstack the packets the chip has sent, all at once
void cyw43_hci_poll();
// Driver memory that is free once the transport opens and the chip runs
inline constexpr u32 CYW43_HCI_SPARE_SIZE = 1984;
u8* cyw43_hci_spare();

} // namespace mite
