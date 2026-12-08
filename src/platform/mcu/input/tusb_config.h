#pragma once

// TinyUSB, as a host on the USB port for the gamepads (see gamepad.hpp), directly or through a hub

#define CFG_TUH_ENABLED             1
#define CFG_TUH_HUB                 1
#define CFG_TUH_DEVICE_MAX          4 // behind the hub
#define CFG_TUH_HID                 4 // interfaces (Xbox gamepads have our own driver)
#define CFG_TUH_HID_EPOUT_BUFSIZE   4 // output reports are never sent
#define CFG_TUH_ENUMERATION_BUFSIZE 512 // also holds the HID report descriptor (499 bytes on the DualShock 4)
#define CFG_TUH_TASK_QUEUE_SZ       16 // events, handled on every scanline
#define PICO_RP2040_USB_FAST_IRQ    1 // keeps the interrupt code in RAM, for flash writes
#ifdef MITE_PIO_USB
#define CFG_TUH_RPI_PIO_USB 1 // on the PIO-USB port instead, TinyUSB's root port 1
#endif
