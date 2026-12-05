#pragma once

#include <base/common.hpp>
#include <pico.h>
#include <array>
#include <optional>

namespace mite {

// The wiring, from the board file (board.cmake lists what each GPIO is for): a function the board
// lacks has no definitions.

struct NesGamepadGpios final
{
    u32 clock;
    u32 latch;
    u32 data;
};

struct SdCardGpios final
{
    u32 spi;
    u32 clock;
    u32 out;
    u32 in;
    u32 select;
    u64 unused; // a bit per GPIO
};

struct LcdGpios final
{
    u32 spi;
    u32 clock;
    u32 out;
    u32 in;
    u32 select;
    u32 data_command;
    u32 reset;
};

constexpr u64 gpio_mask(auto... gpios)
{
    return (0ull | ... | (1ull << gpios));
}

#ifdef MITE_HDMI_LANE_GPIOS
inline constexpr u32 HDMI_LANE_GPIOS[3] = {MITE_HDMI_LANE_GPIOS};
inline constexpr u32 HDMI_CLOCK_GPIO = MITE_HDMI_CLOCK_GPIO;
#ifdef MITE_HDMI_SWAPPED_PAIRS
inline constexpr bool HDMI_SWAPPED_PAIRS = MITE_HDMI_SWAPPED_PAIRS;
#else
inline constexpr bool HDMI_SWAPPED_PAIRS = false;
#endif
#endif
#ifdef MITE_HDMI_DDC_GPIOS
inline constexpr u32 HDMI_DDC_GPIOS[2] = {MITE_HDMI_DDC_GPIOS};
#endif
#ifdef MITE_SD_CARD_GPIOS
inline constexpr std::optional<SdCardGpios> SD_CARD = SdCardGpios{MITE_SD_CARD_SPI, MITE_SD_CARD_GPIOS, gpio_mask(MITE_SD_CARD_UNUSED_GPIOS)};
#else
inline constexpr std::optional<SdCardGpios> SD_CARD;
#endif
#ifdef MITE_PIO_USB_GPIO
inline constexpr u32 PIO_USB_GPIO = MITE_PIO_USB_GPIO;
#ifdef MITE_PIO_USB_POWER_GPIO
inline constexpr u32 PIO_USB_POWER_GPIO = MITE_PIO_USB_POWER_GPIO;
#endif
#endif
#if defined(MITE_NES_GAMEPAD2_GPIOS)
inline constexpr std::array<NesGamepadGpios, 2> NES_GAMEPADS = {{{MITE_NES_GAMEPAD1_GPIOS}, {MITE_NES_GAMEPAD2_GPIOS}}};
#elif defined(MITE_NES_GAMEPAD1_GPIOS)
inline constexpr std::array<NesGamepadGpios, 1> NES_GAMEPADS = {{{MITE_NES_GAMEPAD1_GPIOS}}};
#else
inline constexpr std::array<NesGamepadGpios, 0> NES_GAMEPADS = {};
#endif
#ifdef MITE_LIGHT_GUN_SENSOR_GPIO
inline constexpr u32 LIGHT_GUN_SENSOR_GPIO = MITE_LIGHT_GUN_SENSOR_GPIO;
inline constexpr u32 LIGHT_GUN_TRIGGER_GPIO = MITE_LIGHT_GUN_TRIGGER_GPIO;
// The trigger may share NES gamepad 2's data line, for lack of pins
inline constexpr bool LIGHT_GUN_TRIGGER_HAS_DEDICATED_PIN = NES_GAMEPADS.size() < 2 || LIGHT_GUN_TRIGGER_GPIO != NES_GAMEPADS.back().data;
#endif
#ifdef MITE_LIGHT_GUN_TEST_LED_GPIO
inline constexpr u32 LIGHT_GUN_TEST_LED_GPIO = MITE_LIGHT_GUN_TEST_LED_GPIO;
#endif
#ifdef MITE_COMPOSITE_GPIO_BASE
inline constexpr u32 COMPOSITE_GPIO_BASE = MITE_COMPOSITE_GPIO_BASE;
inline constexpr u32 COMPOSITE_RESISTORS[5] = {MITE_COMPOSITE_RESISTORS};
#endif
#ifdef MITE_LCD_GPIOS
inline constexpr LcdGpios LCD = {MITE_LCD_SPI, MITE_LCD_GPIOS};
#endif
#ifdef MITE_I2S_DATA_GPIO
inline constexpr u32 I2S_DATA_GPIO = MITE_I2S_DATA_GPIO;
inline constexpr u32 I2S_CLOCK_GPIO = MITE_I2S_CLOCK_GPIO;
#endif
#ifdef MITE_TLV320_GPIOS
inline constexpr u32 TLV320_GPIOS[3] = {MITE_TLV320_GPIOS}; // SDA, SCL, reset
#endif
#ifdef MITE_PWM_AUDIO_GPIOS
inline constexpr u32 PWM_AUDIO_GPIOS[2] = {MITE_PWM_AUDIO_GPIOS}; // left, right
#endif
#ifdef MITE_PSRAM_CS_GPIO
inline constexpr u32 PSRAM_CS_GPIO = MITE_PSRAM_CS_GPIO;
#endif
#ifdef MITE_FLASH_RESERVED_END
inline constexpr u32 FLASH_RESERVED_END = MITE_FLASH_RESERVED_END;
#else
inline constexpr u32 FLASH_RESERVED_END = 0;
#endif

// First thing at startup
void board_start();

} // namespace mite
