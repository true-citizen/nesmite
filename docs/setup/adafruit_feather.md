# Adafruit Feather RP2040 / RP2040 DVI / RP2350

The Feather RP2040 DVI has an HDMI port built in. The Feather RP2040 and RP2350 don't, but Adafruit
sells compatible breakouts. None of them has a microSD card slot.

The RP2350 model is faster and supports PSRAM.


## Which file to flash

| Feather RP2040 | Feather RP2040 DVI | Feather RP2350 |
| --- | --- | --- |
| `nesmite_adafruit_feather_rp2040_hdmi.uf2` | `nesmite_adafruit_feather_rp2040_dvi_hdmi.uf2` | `nesmite_adafruit_feather_rp2350_hdmi.uf2` |

For composite video, you will need to
[build the firmware yourself](../llm/boards.md#building-for-a-board). The pins are in
[boards.md](../llm/boards.md#adafruit-boards).


## Wiring

The photos below are from Adafruit's store.

### Feather RP2040

![Adafruit Feather RP2040](photos/adafruit_feather_rp2040.jpeg)

HDMI takes extra pins on the Feather RP2040.

```
                               USB-C end
                          +---------------+
                    RESET |               |
                     3.3V |               |
                     3.3V |               |
                      GND |               |
  HDMI D0+ --- GP26    A0 |               | VBAT
  HDMI D0- --- GP27    A1 |               | EN
  HDMI D1+ --- GP28    A2 |               | VBUS
  HDMI D1- --- GP29    A3 |               | D13   GP13 --- Controller 1 and 2 CLK †
     SD CS --- GP24   D24 |               | D12   GP12 --- Controller 1 and 2 OUT †
               GP25   D25 |               | D11   GP11 --- HDMI CK-
    SD CLK --- GP18   SCK |               | D10   GP10 --- HDMI CK+
   SD MOSI --- GP19  MOSI |               | D9    GP09 --- Controller 1 D0 †
   SD MISO --- GP20  MISO |               | D6    GP08 --- Controller 2 D0, light gun D4 (trigger) †
  HDMI D2- --- GP01    RX |               | D5    GP07 --- Light gun D3 (sensor) †
  HDMI D2+ --- GP00    TX |               | SCL   GP03
               GP06    D4 |               | SDA   GP02
                          +---------------+

† Optional: classic NES controllers and light gun.
```

### Feather RP2040 DVI

![Adafruit Feather RP2040 DVI](photos/adafruit_feather_rp2040_dvi.jpeg)

```
                               USB-C end
                          +---------------+
                    RESET |               |
                     3.3V |               |
                     3.3V |               |
                      GND |               |
               GP26    A0 |               | VBAT
               GP27    A1 |               | EN
               GP28    A2 |               | VBUS
               GP29    A3 |               | D13   GP13 --- Controller 1 and 2 CLK †
     SD CS --- GP24   D24 |               | D12   GP12 --- Controller 1 and 2 OUT †
               GP25   D25 |               | D11   GP11
    SD CLK --- GP14   SCK |               | D10   GP10
   SD MOSI --- GP15  MOSI |               | D9    GP09 --- Controller 1 D0 †
   SD MISO --- GP08  MISO |               | D6    GP06 --- Controller 2 D0, light gun D4 (trigger) †
               GP01    RX |               | D5    GP05 --- Light gun D3 (sensor) †
               GP00    TX |               | SCL   GP03
                   HPD_3V |               | SDA   GP02
                          +---------------+
                               HDMI end

† Optional: classic NES controllers and light gun.
```

### Feather RP2350

![Adafruit Feather RP2350](photos/adafruit_feather_rp2350.jpeg)

```
                                   USB-C end
                              +---------------+
                        RESET |               |
                         3.3V |               |
                         3.3V |               |
                          GND |               |
               GP26        A0 |               | VBAT
               GP27        A1 |               | EN
               GP28        A2 |               | VBUS
               GP29        A3 |               | D13   GP07 --- Controller 1 and 2 CLK †
     SD CS --- GP24       D24 |               | D12   GP04 --- Controller 1 and 2 OUT †
               GP25       D25 |               | D11   GP11
    SD CLK --- GP22       SCK |               | D10   GP10
   SD MOSI --- GP23      MOSI |               | D9    GP09 --- Controller 1 D0 †
   SD MISO --- GP20      MISO |               | D6    GP06 --- Controller 2 D0, light gun D4 (trigger) †
               GP01        RX |               | D5    GP05 --- Light gun D3 (sensor) †
               GP00        TX |               | SCL   GP03
               GP08  PSRAM_CS |               | SDA   GP02
                              +---------------+

† Optional: classic NES controllers and light gun.
```

### HDMI

![Adafruit DVI breakout](photos/adafruit_dvi_breakout.jpeg)
![Adafruit HSTX to DVI adapter](photos/adafruit_rp2350_hstx_to_dvi_adapter.jpeg)

The Feather RP2040 DVI needs no wiring: plug the display into its HDMI port.

The Feather RP2040 can be wired to an [HDMI breakout](https://www.adafruit.com/product/4984). Keep
the wires short and connect GND. Most displays show nothing unless the breakout's +5V pad is powered
from VBUS.

The Feather RP2350 sends the HDMI signal out of its HSTX connector, through an
[HDMI adapter](https://www.adafruit.com/product/6055). Adafruit has a
[guide](https://learn.adafruit.com/using-dvi-video-in-circuitpython/adafruit-hardware) for
connecting it the right way.

### SD card

![Adafruit MicroSD card breakout](photos/adafruit_microsd_card_breakout.jpeg)

Power the module from 3.3V, or from VBUS if it asks for 5 V, and connect its GND.

| Diagram | Role | Also labeled |
| --- | --- | --- |
| SD CLK | Clock | SCK |
| SD MOSI | Data In | DI, SI, CMD |
| SD MISO | Data Out | DO, SO, D0 |
| SD CS | Chip Select | SS, D3 |

DI and DO end in a letter, not a digit. Leave D1, D2, and DET unconnected.

### USB gamepads

Plug a gamepad into the USB port through an OTG adapter. The board then needs power from elsewhere:
feed 5 V into the VBUS pin.

For two-player games, plug a USB-A hub through the OTG adapter. A USB-C hub is unlikely to work, for
the same reason as on the PiZero boards.

### NES controllers and light gun

You can also use classic NES peripherals. See NESdev's
[controller port pinout](https://www.nesdev.org/wiki/Controller_port_pinout#Pinout). Both
controllers share the CLK and OUT pins.

Connect GND and power them from 3.3V, which should be enough for modern clones. 5 V can damage the
board.

The light gun trigger shares the D0 pin of controller 2, so unplug controller 2 while using it.
