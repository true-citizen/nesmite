# Adafruit Metro RP2040 / RP2350

Neither board has an HDMI port built in. Adafruit sells compatible breakouts.

The RP2350 model is faster and supports PSRAM.


## Which file to flash

| Metro RP2040 | Metro RP2350 |
| --- | --- |
| `nesmite_adafruit_metro_rp2040_hdmi.uf2` | `nesmite_adafruit_metro_rp2350_hdmi.uf2` |

For composite video, you will need to
[build the firmware yourself](../llm/boards.md#building-for-a-board). The pins are in
[boards.md](../llm/boards.md#adafruit-boards).


## Wiring

The photos below are from Adafruit's store.

### Metro RP2040

![Adafruit Metro RP2040](photos/adafruit_metro_rp2040.jpeg)

HDMI takes extra pins on the Metro RP2040.

```
                                                              USB-C end
                                                        +-------------------+
                                                        |                   | SCL   GP17
                                                        |                   | SDA   GP16
                                                        |                   | 3.3V
                                                        |                   | GND
                                                     NC |                   | D13   GP13 --- I2S LRCK / PWM R ‡
                                                   3.3V |                   | D12   GP12 --- I2S BCLK / PWM L ‡
                                                  RESET |                   | D11   GP11 --- I2S DIN ‡
                                                   3.3V |                   | D10   GP10 --- Light gun D3 (sensor) †
                                                     5V |                   | D9    GP09 --- HDMI D2-
                                                    GND |                   | D8    GP08 --- HDMI D2+
                                                    GND |                   |
                                                    VIN |                   | D7    GP07 --- HDMI D1-
                                                        |                   | D6    GP06 --- HDMI D1+
                 Controller 1 and 2 CLK † --- GP26   A0 |                   | D5    GP05 --- HDMI D0-
                 Controller 1 and 2 OUT † --- GP27   A1 |                   | D4    GP04 --- HDMI D0+
                        Controller 1 D0 † --- GP28   A2 |                   | D3    GP03 --- HDMI CK-
Controller 2 D0, light gun D4 (trigger) † --- GP29   A3 |                   | D2    GP02 --- HDMI CK+
                                              GP24  D24 |                   | TX
                                              GP25  D25 |                   | RX
                                                        +-------------------+

† Optional: classic NES controllers and light gun.
‡ Optional: I2S or PWM audio.
```

### Metro RP2350

![Adafruit Metro RP2350](photos/adafruit_metro_rp2350.jpeg)

```
                                                              USB-C end
                                                        +-------------------+
                                                        |                   | SCL   GP21
                                                        |                   | SDA   GP20
                                                        |                   | 3.3V
                                                        |                   | GND
                                                     NC |                   | D23   GP23 --- I2S LRCK / PWM R ‡
                                                   3.3V |                   | D22   GP22 --- I2S BCLK / PWM L ‡
                                                  RESET |                   | D11   GP11 --- I2S DIN ‡
                                                   3.3V |                   | D10   GP10 --- Light gun D3 (sensor) †
                                                     5V |                   | D9    GP09
                                                    GND |                   | D8    GP08
                                                    GND |                   |
                                                    VIN |                   | D7    GP07
                                                        |                   | D6    GP06
                 Controller 1 and 2 CLK † --- GP41   A0 |                   | D5    GP05
                 Controller 1 and 2 OUT † --- GP42   A1 |                   | D4    GP04
                        Controller 1 D0 † --- GP43   A2 |                   | D3    GP03
Controller 2 D0, light gun D4 (trigger) † --- GP44   A3 |                   | D2    GP02
                                              GP45   A4 |                   | TX
                                              GP46   A5 |                   | RX
                                                        +-------------------+

† Optional: classic NES controllers and light gun.
‡ Optional: I2S or PWM audio.
```

### HDMI

![Adafruit DVI breakout](photos/adafruit_dvi_breakout.jpeg)
![Adafruit HSTX to DVI adapter](photos/adafruit_rp2350_hstx_to_dvi_adapter.jpeg)

The Metro RP2040 can be wired to an [HDMI breakout](https://www.adafruit.com/product/4984). Keep the
wires short and connect GND. Most displays show nothing unless the breakout's +5V pad is powered
from 5V.

The Metro RP2350 sends the HDMI signal out of its HSTX connector, through an
[HDMI adapter](https://www.adafruit.com/product/6055). Adafruit has a
[guide](https://learn.adafruit.com/using-dvi-video-in-circuitpython/adafruit-hardware) for
connecting it the right way.

### Audio

Sound goes to HDMI by default. Alternatively, wire an [I2S breakout](i2s_audio.md) or a
[PWM filter](pwm_audio.md) and pick it from Settings / Audio Out.

### USB gamepads

The USB-C port on the Metro is designed to only draw power, not deliver it. So it can't easily host
a USB device. Even if the board is powered from the DC jack, no current will flow into the gamepad.
Use a USB-C OTG Y-cable instead, so it feeds 5 V into both the board and gamepad.

Alternatively, NESmite can drive a second USB port (PIO-USB), but you'll need to
[build the firmware yourself](../llm/boards.md#building-for-a-board) and wire the USB socket:

* On the Metro RP2040, wire D+ to the D24 pin and D- to the D25 pin, and power it from 5V.
* On the Metro RP2350, wire the dedicated USB Host pins. Boards with an RP2350 A2 chip also need a
  4.7 kΩ resistor from each of D+ and D- to GND (chip defect E9).

For two-player games, plug a USB hub into either port.

### NES controllers and light gun

You can also use classic NES peripherals. See NESdev's
[controller port pinout](https://www.nesdev.org/wiki/Controller_port_pinout#Pinout). Both
controllers share the CLK and OUT pins.

Connect GND and power them from 3.3V, which should be enough for modern clones. 5 V can damage the
board.

The light gun trigger shares the D0 pin of controller 2, so unplug controller 2 while using it.
