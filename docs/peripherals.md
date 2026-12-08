# Peripherals on the board

What plugs into the board to play: up to two USB or [Bluetooth](#bluetooth-gamepads) gamepads, two
NES gamepads, and the [light gun](#light-gun) on port 2. A player's NES gamepad and USB or Bluetooth
gamepad act as one controller. Their wiring is in the setup pages
([PiZero](setup/waveshare_pizero.md#nes-controllers-and-light-gun),
[Pico](setup/raspberry_pi_pico.md#nes-controllers-and-light-gun),
[Feather](setup/adafruit_feather.md#nes-controllers-and-light-gun),
[Metro](setup/adafruit_metro.md#nes-controllers-and-light-gun),
[Fruit Jam](setup/adafruit_fruit_jam.md#nes-controllers-and-light-gun)).

The USB gamepad drivers are in `src/platform/mcu/input/`. The code for the board's USB port,
Bluetooth and NES gamepad GPIOs is in `src/platform/pico/input/`. The mapping to NES buttons
(`gamepad_controller_buttons()`) and the Start shortcuts are shared with the PC, in
`src/platform/common/input/`.


## Buttons

A and B are the right and bottom face buttons, and the top and left ones are their turbo versions.
The left stick works like the D-pad. On controller 1, Select+Start opens the quick menu, and Start
held with a direction quick saves, quick loads or changes the speed ([ui.md](ui.md#shortcuts)).


## Players

USB and Bluetooth gamepads are numbered in the order they connected, and when one disconnects, those
after it move up, so a gamepad left alone is always player 1. With both players taken, a new
gamepad, once known to be one, drops that of player 1: the newest wins, so a gamepad just picked up
always plays. A dropped Bluetooth gamepad is disconnected, a USB one ignored until plugged in again.


## USB gamepads

The TinyUSB library runs as a USB host, either on the chip's own USB port or on the
[PIO-USB port](#pio-usb-port). On the PiZero boards, the chip's own port is the one labeled USB, and
the power then goes into the one labeled PIO-USB. Gamepads plug in directly or through a hub. One of
two drivers reads their buttons and sticks (`GamepadState`):

* **HID gamepads** (`gamepad_hid.cpp`). The driver finds the buttons and sticks in the gamepad's
  report descriptor, so any generic HID gamepad works, as do the DualShock 4 and the DualSense. It
  assumes the buttons are numbered as on SNES-style gamepads, or as on Sony or Microsoft ones (by
  USB vendor), so on other gamepads some buttons may be in other places.
* **Xbox gamepads** (`gamepad_xbox.cpp`). NESmite's own TinyUSB driver, modeled on `xpad` in Linux.
  It handles Xbox 360 and other XInput gamepads, and Xbox One and Series gamepads.

The chip's USB controller polls each gamepad by itself, every 2 ms. The interval that the gamepad
asks for (10 ms on the test gamepad) is only the longest it accepts. Core 0 handles the answers on
every scanline, and when the game reads the controller. Slow work, such as the waits while a device
connects, runs once per frame (`gamepad_update_timers()`), so that it can't stall the game.

TinyUSB is kept in `third_party/tinyusb/`, so that SDK updates don't change it. Its README there
says how to update it.

### Hubs

Through a hub, two gamepads work at a time. USB has three speeds: low (1.5 Mbit/s) for simple
devices such as cheap gamepads, mice and keyboards; full (12 Mbit/s); and high (480 Mbit/s), which
PCs support but these chips don't.

### PIO-USB port

Built with `-DMITE_PIO_USB=ON`, the firmware reads the gamepads on the board's PIO-USB port instead.
On a PiZero, that's the USB-C port labeled PIO-USB, and the power goes into the one labeled USB.

That port has no USB controller behind it. The CPU generates its signals with a PIO block (the
chip's programmable I/O), through Pico-PIO-USB (`third_party/pico_pio_usb/`), which TinyUSB uses as
its driver. This has costs:

* **One port only.** TinyUSB drives a single port, so the chip's own port goes unused, and two
  gamepads need a hub.
* **CPU time.** The CPU sends the packets of each 1 ms USB frame itself, in a timer interrupt on
  core 0, and waits until each transfer ends. A DualShock 4, which sends 64 bytes every 2 ms, takes
  about 4% of core 0's time. That's why the option is off by default.
* **A PIO block.** On the RP2040, PIO-USB takes the second of its two PIO blocks. I2S audio then
  moves into the first, beside the video.

On a Pico, with a USB socket on the PIO-USB GPIOs, every gamepad works, directly or through a hub,
and can be plugged in and unplugged at any time. Two things get in the way on other boards:

* **The stock PiZero boards** wire their PIO-USB port for a USB device. A 2.2 kΩ pull-up on D+ (R34
  on the RP2040-PiZero, R22 on the RP2350-PiZero) tells a PC that a full-speed device is attached.
  Full-speed gamepads, such as the DualShock 4, still work when plugged in directly. A low-speed
  gamepad pulls D- up instead, so both lines are high, which USB doesn't allow, and the gamepad
  never connects. Low-speed gamepads work through a hub that is plugged in before power-up.
* **RP2350 A2 chips** have erratum E9: once something has pulled a GPIO high, its pull-down can't
  bring it low again. The data lines then stay high, and the firmware never sees a device. An
  external 4.7 kΩ pull-down on each of D+ and D- fixes it. It must be 8.2 kΩ or less to overcome the
  E9 leakage, and large enough that a device's 1.5 kΩ pull-up still wins. A4 chips don't need these
  resistors. On an RP2350-PiZero with an A2 chip, the D+ pull-up adds to the problem: the firmware
  sees a device only if it's there at power-up, so only a full-speed gamepad plugged in directly, or
  a hub, works.

### Known problems

* **Gamepads after a bus reset.** Some stop sending input until they're replugged. That's why the
  first Ctrl+C in `device.py play` stops the firmware cleanly, and the firmware deconfigures the
  gamepads as it stops.
* **USB-C hubs on the PiZero boards.** A hub with a USB-C plug isn't detected on either port. Both
  ports have 5.1 kΩ pull-downs on their CC lines, which tell the hub that it's plugged into a
  device, so it never switches on. Replacing them with 56 kΩ pull-ups to 5 V fixes it. Hubs with a
  USB-A plug ignore CC and work.


## Bluetooth gamepads

On boards with a CYW43439 wireless chip (`pico_w` and `pico2_w` builds), Bluetooth gamepads connect
too: over Bluetooth Classic, the DualShock 4, the DualSense and Xbox One gamepads on their firmware
4.8, and over Bluetooth LE (BLE), Xbox One gamepads on their later firmware (5.x). BTstack, from the
SDK, runs the protocols (`bluetooth.cpp`), and the HID parser reads their reports
(`hid_report.cpp`). On the Xbox 4.8 firmware, View is a separate Back key, read as Select, and the
Xbox button comes in another report, ignored. The chip firmware has its own flash area
([firmware.md](firmware.md#flash)).

### Pairing

A gamepad bonds with one host at a time, so pairing it with the board unbinds it from its console.
Pairing therefore happens only when the player asks, from BT PAIRING in Home
([ui.md](ui.md#home-1)), over the air: the board finds the gamepad held in pairing mode (Share+PS on
Sony gamepads) and pairs it. Pairing over USB, as Sony consoles do, was dropped: plugging a gamepad
in to charge it would unbind it. While the notice is open, a gamepad that knows the board may also
pair by itself. At other times, new pairings are refused. With two gamepads connected, pairing waits
until one is turned off ([RAM](#ram)). Start + A on BT PAIRING forgets all pairings, for testing.

Over BLE, the board pairs a gamepad that advertises being discoverable, which tells pairing mode
from a gamepad turning on. It uses legacy pairing: LE Secure Connections would add elliptic-curve
code, and the Xbox gamepad doesn't need it.

The pairings are kept on the SD card ([storage.md](storage.md#files)), up to 8, the oldest replaced,
BLE bonds included. They aren't kept in flash, which pico-bootLoader builds share with other
programs. A gamepad that refuses the board's key is forgotten, so that it can pair again. A
DualShock 4 that kept a key the board lost stalls pairing midway: the board starts over after a few
seconds, and it paired after a few tries.

An Xbox gamepad that reconnects asks for its HID channel before the link is encrypted. BTstack's
default security mode 4 hangs up on that, so the board uses mode 2, which holds the request until
encryption is up, and still requires it.

A gamepad that goes out of range can reconnect only once the board drops its old link, which the
board does after 5 s of silence instead of the Bluetooth default of 20 s.

A BLE gamepad reconnects by advertising: the radio connects to the paired ones on its own, from a
whitelist. Its reports come once per connection interval, for which the board asks 7.5 ms, as the
radio picks the longest allowed.

### Cost on core 0

Through the SDK driver, each report took about 80 small SPI transfers with the chip, and its bus
sleep stalled core 0 for milliseconds: in all, about a third of the time on core 0. Three changes
bring it to about 1%:

* **A transport of our own** (`cyw43_hci.cpp`) reads all the packets waiting at once, and keeps the
  chip's address window on its buffers, where the SDK moved it away and back around each access. It
  also replaces the SDK interrupt and async context glue, so the bus never sleeps.
* **No controller-to-host flow control**, which sent the chip a command for each packet received.
* **Polls when they count:** when the game latches the controllers, and every 8 ms for the
  connection traffic. With nothing connected and no pairing under way, every 100 ms: a gamepad
  connects up to that much later, and play loses almost nothing. A timer interrupt signals when a
  poll is due, because reading the timer on every scanline (a slow peripheral access) cost more than
  the idle polls themselves.

### RAM

The Bluetooth stack is pared down to save RAM, which is scarce on the RP2040 (`btstack_config.h`):

* **Two gamepads at a time.** To connect or pair another, turn one off first.
* **Smaller packets.** BTstack's default of about 1 KiB is cut to 256 bytes. Reports are under 100
  bytes, and longer data such as report descriptors arrives in pieces. The transport reads the
  waiting packets a buffer at a time until none is left, or reports would pile up on the chip.
* **No GATT server buffers.** The board only reads from gamepads, so it never needs them.
* **Report descriptors in a spare driver buffer.** The CYW43 driver sends every transfer through a 2
  KiB buffer, but only Wi-Fi traffic and the startup commands need all of it. Once Wi-Fi is up,
  Bluetooth uses only the first 64 bytes. The rest holds the driver's temporary allocations while it
  loads the Bluetooth firmware, since the firmware has no heap, and then the report descriptors,
  which have been under 400 bytes each so far.

## NES gamepads

Two NES gamepads, or clones, go on the board's NES gamepad GPIOs (some boards wire only one),
powered at 3.3 V.

`nes_gamepads_read()` reads both whenever the game latches the controllers. A read takes about 18
µs, close to the NES's timing. At normal speed, the emulator runs at most 8 lines ahead of the
picture ([firmware.md](firmware.md#two-cores-one-frame-buffer)), so the read happens at most half a
millisecond earlier than on a NES. Clones could handle a faster read, but the CD4021B chip in
official gamepads is slower at 3.3 V than at its rated 5 V, so the read keeps the NES's pace.

A pull-up on the data line makes an empty port read as no buttons pressed. As on a NES, nothing
tells whether a gamepad is plugged in.


## Light gun

The light gun plugs into port 2, in place of gamepad 2. On a NES, the game simply reads port 2 as
the device it expects. The emulator has to know which device is plugged in, so the board detects it.

A gun holds its light sensor's line low, and releases it only briefly when it sees light. Without a
gun, the pull-up holds the line high. So the board decides that a gun is plugged in as soon as it
sees the line low, and that it's unplugged after a second without seeing it low (`end_frame()` in
`main.cpp`). While a gun is plugged in, each read of the controller 2 register (`$4017`) reads the
gun's lines at that moment (`frontend_get_light_gun_state()`), because games time the light within a
frame.

Each read first waits until the output is within a few lines of the emulator (`LIGHT_GUN_LEAD`), as
a larger lead adds to the display's delay. Core 0 then has little slack, so once the trigger has
been pulled, the sound is rendered in smaller batches.

The board looks for a gun only when it reads the gamepads (in `device.py play`, or when running
standalone). Scripted runs then match the PC's headless runs, which have no gun. On the PC, the
mouse aims the gun in the window ([pc.md](pc.md#light-gun)).

### Measurements

`device.py light_gun_test pico_composite` flashes an LED that is wired to the board's light gun test
LED GPIO and held in front of the gun's lens. The sensor line rises within a few µs of a flash, even
a flash of 50 µs, and stays high for about 1 ms (16 scanlines) after it. Releasing the trigger
bounces for up to 1 ms. The NES doesn't debounce it, so neither does the firmware.

### Without a CRT

A composite build with `-DMITE_LIGHT_GUN_LED=ON` uses the same LED as a stand-in for a CRT, as if
the gun were aimed at the whole screen. Core 1 lights the LED while it sends a line that has a
bright pixel. It does so as the line leaves the board, up to 8 lines after the emulator drew it, so
the gun sees a CRT's timing.

Games check a shot by drawing a black frame, then a white box over each target. As the LED lights
for every bright line, every shot hits. On an LCD monitor's composite input, which showed the
picture less than 10 ms late, Duck Hunt played correctly. Gumshoe missed the targets in the lower
third of the screen, because their light came after the game had stopped looking.
