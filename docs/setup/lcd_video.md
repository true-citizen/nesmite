# LCD video

![ILI9341 on a breadboard](photos/spi_lcd_ili9341.jpeg)
![SPI LCD modules](photos/spi_lcd_modules.jpeg)

NESmite can show games on a small SPI LCD module. It supports ILI9341 and ST7789 panels of at least
240x240 pixels.

Add an [I2S](i2s_audio.md) or [PWM](pwm_audio.md) circuit for audio.

## Limitations

* Content is cropped to fit 240 pixels.
* NESmite can't rotate the image. It draws in the display's native orientation to keep latency low.

## Tearing

The panel redraws itself on its own clock. NESmite avoids tearing by asking the panel which line it
is drawing and timing each frame to stay behind it. The panel can reply over the dedicated SDO line,
or over SDI when the module has no SDO. If a module lacks SDO and also blocks reading over SDI (such
as in a 5V compatible design), the image will be jerky and tear.


## Wiring

Power the module from 3V3 and connect GND. If the screen stays dark, connect the backlight pin (LED,
BL or BLK) to 3V3.

| Module pin | Also labeled | Pico |
| --- | --- | --- |
| SCK | SCL | GP14 (19) |
| SDI | SDA, MOSI | GP15 (20) |
| SDO | MISO | GP12 (16) |
| CS | | GP13 (17) |
| DC | | GP16 (21) |
| RES | RST | GP17 (22) |

Some modules lack SDO and either CS or RES. Leave those Pico pins unconnected.

Only the Raspberry Pi Pico boards have LCD pins defined. For another board, add them to its
[board file](../llm/boards.md#your-own-board).


## Building the firmware

The firmware can't detect which module you have, so there's no ready-made file. You
[build it yourself](../llm/boards.md#building-for-a-board) (as `pico_lcd` / `pico_w_lcd` /
`pico2_lcd` / `pico2_w_lcd`) with these options:

| Option | Value  |
| --- | --- |
| `MITE_LCD_CONTROLLER` | `ili9341` (default) or `st7789` |
| `MITE_LCD_OFFSET_TOP` | 40 to center the picture on a 240x320 panel |
| `MITE_LCD_INVERT_COLORS` | `ON` if colors look like a negative |
| `MITE_LCD_SWAP_RED_BLUE` | `ON` if red and blue are swapped |

For example, a Pico 2 with a 240x320 ST7789:

```sh
cmake -S . -B ../mite_build_pico2_lcd -G Ninja -DMITE_BUILD=pico2_lcd -DMITE_LCD_CONTROLLER=st7789 \
    -DMITE_LCD_OFFSET_TOP=40
cmake --build ../mite_build_pico2_lcd --target mite_uf2
```
