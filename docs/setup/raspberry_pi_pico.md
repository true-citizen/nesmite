# Raspberry Pi Pico

![Raspberry Pi Pico 2 with SD card, composite video, and PWM audio](photos/pico_composite_pwm.jpeg)

The regular Raspberry Pi Pico boards are great for experimentation. The Pico in the picture is
powered from the top rail. It has an SD card and a USB gamepad connected, and PWM generates the
audio through an RC filter. For composite video, the Pico produces variable voltage through a
resistor ladder. Note that the rail on the bottom is _not_ powered. It's just a convenient way to
join the resistors before the video signal leaves for the TV.


## Which file to flash

It depends on the display:

* **HDMI** for modern TVs and monitors.
* **Composite video** for CRT TVs.

| Setup | Pico | Pico W | Pico 2 | Pico 2 W |
| --- | --- | --- | --- | --- |
| HDMI | `nesmite_pico_hdmi.uf2` | `nesmite_pico_w_hdmi.uf2` | `nesmite_pico2_hdmi.uf2` | `nesmite_pico2_w_hdmi.uf2` |
| Composite video | `nesmite_pico_composite.uf2` | `nesmite_pico_w_composite.uf2` | `nesmite_pico2_composite.uf2` | `nesmite_pico2_w_composite.uf2` |

The W firmware supports [Bluetooth gamepads](#bluetooth-gamepads). If you don't plan on using
Bluetooth, use the non-W firmware instead.

## Wiring

The wiring depends on the file you flash.

The HDMI, controller, light gun, and SD card pins are the same as in pico-infonesPlus.

### HDMI

The [Pico DVI Sock](https://github.com/Wren6991/Pico-DVI-Sock) solders onto the end of the Pico. An
[HDMI breakout](https://www.adafruit.com/product/4984) also works. Keep the wires short, connect
GND, and put a 270 Ω resistor in each signal wire, unless the breakout already has them. Most
displays show nothing unless the breakout's +5V pad is powered from VBUS.

```
                               USB port
                            +-----------+
I2S BCLK / PWM L ‡ --- GP00 |  1     40 | VBUS
I2S LRCK / PWM R ‡ --- GP01 |  2     39 | VSYS
                        GND |  3     38 | GND
            SD CLK --- GP02 |  4     37 | 3V3_EN
           SD MOSI --- GP03 |  5     36 | 3V3
           SD MISO --- GP04 |  6     35 | ADC_VREF
             SD CS --- GP05 |  7     34 | GP28     --- Light gun D4 (trigger) †
                        GND |  8     33 | AGND
Controller 1 CLK † --- GP06 |  9     32 | GP27     --- Light gun D3 (sensor) †
 Controller 1 D0 † --- GP07 | 10     31 | GP26     --- I2S DIN ‡
Controller 1 OUT † --- GP08 | 11     30 | RUN
Controller 2 CLK † --- GP09 | 12     29 | GP22
                        GND | 13     28 | GND
 Controller 2 D0 † --- GP10 | 14     27 | GP21
Controller 2 OUT † --- GP11 | 15     26 | GP20
          HDMI D0+ --- GP12 | 16     25 | GP19     --- HDMI D1-
          HDMI D0- --- GP13 | 17     24 | GP18     --- HDMI D1+
                        GND | 18     23 | GND
          HDMI CK+ --- GP14 | 19     22 | GP17     --- HDMI D2-
          HDMI CK- --- GP15 | 20     21 | GP16     --- HDMI D2+
                            +-----------+

† Optional: classic NES controllers and light gun.
‡ Optional: I2S or PWM audio.
```

### Composite video

C1 to C5 of the [composite video circuit](composite_video.md) and the pins of the
[I2S](i2s_audio.md) or [PWM](pwm_audio.md) circuit:

```
                               USB port
                            +-----------+
  I2S BCLK / PWM L --- GP00 |  1     40 | VBUS
  I2S LRCK / PWM R --- GP01 |  2     39 | VSYS
                        GND |  3     38 | GND
            SD CLK --- GP02 |  4     37 | 3V3_EN
           SD MOSI --- GP03 |  5     36 | 3V3
           SD MISO --- GP04 |  6     35 | ADC_VREF
             SD CS --- GP05 |  7     34 | GP28     --- Light gun D4 (trigger) †
                        GND |  8     33 | AGND
Controller 1 CLK † --- GP06 |  9     32 | GP27     --- Light gun D3 (sensor) †
 Controller 1 D0 † --- GP07 | 10     31 | GP26     --- I2S DIN
Controller 1 OUT † --- GP08 | 11     30 | RUN
Controller 2 CLK † --- GP09 | 12     29 | GP22
                        GND | 13     28 | GND
 Controller 2 D0 † --- GP10 | 14     27 | GP21
Controller 2 OUT † --- GP11 | 15     26 | GP20     --- C5 (220 Ω)
                       GP12 | 16     25 | GP19     --- C4 (470 Ω)
                       GP13 | 17     24 | GP18     --- C3 (1 kΩ)
                        GND | 18     23 | GND
                       GP14 | 19     22 | GP17     --- C2 (2.2 kΩ)
                       GP15 | 20     21 | GP16     --- C1 (4.7 kΩ)
                            +-----------+

† Optional: classic NES controllers and light gun.
```

### LCD

An SPI LCD module also works, with a firmware you build yourself: see [LCD video](lcd_video.md).

### Audio

Sound goes to HDMI by default. Alternatively, wire an [I2S breakout](i2s_audio.md) or a
[PWM filter](pwm_audio.md) and pick it from Settings / Audio Out. Composite video carries no sound,
so it needs one of them.

Power the PWM filter from VSYS, and connect its ground to AGND.

### SD card

Power the module from 3V3, or from VSYS if it asks for 5 V, and connect its GND.

| Diagram | Role | Also labeled |
| --- | --- | --- |
| SD CLK | Clock | SCK |
| SD MOSI | Data In | DI, SI, CMD |
| SD MISO | Data Out | DO, SO, D0 |
| SD CS | Chip Select | SS, D3 |

DI and DO end in a letter, not a digit. Leave D1, D2, and DET unconnected.

### USB gamepads

Plug a gamepad into the Pico's USB port through an OTG adapter. The board then needs power from
elsewhere: feed 5 V into the VBUS pin.

For two-player games, plug a USB hub through the OTG adapter.

### Bluetooth gamepads

Needs the W firmware installed on a Pico W or Pico 2 W.

For first time pairing, plug the controller over USB, then open Settings > BT pairing. Unplug the
controller, then start the pairing sequence. The pairing is stored on SD card, so next time the
controller will connect automatically.

### NES controllers and light gun

You can also use classic NES peripherals. See NESdev's
[controller port pinout](https://www.nesdev.org/wiki/Controller_port_pinout#Pinout).

Connect GND and power them from 3V3, which should be enough for modern clones. 5 V can damage the
board.
