# Waveshare RP2350-Tiny: no HDMI port and no SD slot. Only the pads on its edges are used, so HDMI
# comes from the PIO, as the HSTX GPIOs reach the back pads. GP27-29 go through 47 ohm resistors.
# GP16 drives the RGB LED. GP23 is driven high, as the SDK header mistakes it for a regulator pin.
set(PICO_BOARD waveshare_rp2350_tiny)

set(MITE_HDMI_LANE_GPIOS 4 2 0)
set(MITE_HDMI_CLOCK_GPIO 6)
set(MITE_SD_CARD_SPI 1)
set(MITE_SD_CARD_GPIOS 26 27 28 29)

set(MITE_NES_GAMEPAD1_GPIOS 13 12 11)
set(MITE_NES_GAMEPAD2_GPIOS 13 12 10)
set(MITE_LIGHT_GUN_SENSOR_GPIO 9)
set(MITE_LIGHT_GUN_TRIGGER_GPIO 10) # shares the data GPIO of NES gamepad 2
set(MITE_COMPOSITE_GPIO_BASE 0)
set(MITE_COMPOSITE_RESISTORS 4700 2200 1000 470 220)
set(MITE_I2S_DATA_GPIO 8)
set(MITE_I2S_CLOCK_GPIO 14)
set(MITE_PWM_AUDIO_GPIOS 14 15)
