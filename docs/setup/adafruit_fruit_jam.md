# Adafruit Fruit Jam

![Adafruit Fruit Jam](photos/adafruit_fruit_jam_rp2350.jpeg)

(photo from Adafruit's store)

The board has HDMI, a microSD card slot, two USB-A ports, a headphone jack, and PSRAM built in.
Settings / Audio Out picks HDMI or I2S (the headphone jack and speaker).

## Which file to flash

`nesmite_adafruit_fruit_jam_hdmi_piousb.uf2`

For composite video, you will need to
[build the firmware yourself](../llm/boards.md#building-for-a-board). The pins are in
[boards.md](../llm/boards.md#fruit-jam).


## Wiring

No wiring is needed unless you plan to use the classic NES controllers and light gun.

```
                                                             +---------+
                                                          5V |  1   2  | 5V
                                                        3.3V |  3   4  | 3.3V
                                                         GND |  5   6  | GND
                 Controller 1 and 2 OUT † --- GP10       D10 |  7   8  | SCL          GP21
                 Controller 1 and 2 CLK † --- GP09        D9 |  9  10  | SDA          GP20
                  Light gun D3 (sensor) † --- GP08        D8 | 11  12  | BUTTON1      GP00
Controller 2 D0, light gun D4 (trigger) † --- GP07        D7 | 13  14  | D-3
                        Controller 1 D0 † --- GP06        D6 | 15  16  | D+3
                                              GP45        A5 | 17  18  | MOSI         GP31
                                              GP44        A4 | 19  20  | MISO         GP28
                                              GP43        A3 | 21  22  | SCK          GP30
                                              GP42        A2 | 23  24  | PERIPH_RST   GP22
                                              GP41        A1 | 25  26  | RESET
                                                         GND | 27  28  | GND
                                                        3.3V | 29  30  | 3.3V
                                                          5V | 31  32  | 5V
                                                             +---------+

† Optional: classic NES controllers and light gun.
```

### USB gamepads

Plug up to two gamepads into the USB-A ports and power the board through its USB-C port.

### NES controllers and light gun

You can also use classic NES peripherals. See NESdev's
[controller port pinout](https://www.nesdev.org/wiki/Controller_port_pinout#Pinout). Both
controllers share the CLK and OUT pins.

Connect GND and power them from 3.3V, which should be enough for modern clones. 5 V can damage the
board.

The light gun trigger shares the D0 pin of controller 2, so unplug controller 2 while using it.
