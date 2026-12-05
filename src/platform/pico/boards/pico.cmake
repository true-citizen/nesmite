# Raspberry Pi Pico and Pico W (the wireless chip uses none of these GPIOs): no HDMI port and no SD
# slot. The Pico DVI Sock on GP12-19 adds HDMI, and a breakout adds an SD card. Wired like the
# PicoNES PCB v2.x, which carries a Pico. Composite takes five GPIOs in a row on the right edge. An
# LCD takes the first six GPIOs of the DVI Sock, on SPI1, as the SD card uses SPI0.
# Audio and PIO-USB use the remaining GPIOs, none of them HDMI's, so that they work alongside HDMI.
set(PICO_BOARD pico)

set(MITE_HDMI_LANE_GPIOS 12 18 16)
set(MITE_HDMI_CLOCK_GPIO 14)
set(MITE_SD_CARD_SPI 0)
set(MITE_SD_CARD_GPIOS 2 3 4 5)
set(MITE_PIO_USB_GPIO 21)

set(MITE_NES_GAMEPAD1_GPIOS 6 8 7)
set(MITE_NES_GAMEPAD2_GPIOS 9 11 10)
set(MITE_LIGHT_GUN_SENSOR_GPIO 27)
set(MITE_LIGHT_GUN_TRIGGER_GPIO 28)
set(MITE_COMPOSITE_GPIO_BASE 16)
set(MITE_COMPOSITE_RESISTORS 4700 2200 1000 470 220)
set(MITE_LCD_SPI 1)
set(MITE_LCD_GPIOS 14 15 12 13 16 17)
set(MITE_I2S_DATA_GPIO 26)
set(MITE_I2S_CLOCK_GPIO 0)
set(MITE_PWM_AUDIO_GPIOS 0 1)
set(MITE_LIGHT_GUN_TEST_LED_GPIO 15)
