// Checks the board's wiring (board.hpp), once per firmware rather than in each file that includes it,
// and sets up its power
#include <platform/pico/board.hpp>
#include <hardware/adc.h>
#include <hardware/gpio.h>
#include <initializer_list>

namespace mite {

// Held low from startup until I2S plays: the reset of the TLV320 codec, which on the Fruit Jam also
// resets the Wi-Fi chip. In reset, they draw no power.
#ifdef MITE_TLV320_GPIOS
#define RESET_GPIO TLV320_GPIOS[2]
#endif

#if defined(MITE_PSRAM_CS_GPIO) && (PICO_RP2040 || !(MITE_PSRAM_CS_GPIO == 0 || MITE_PSRAM_CS_GPIO == 8 || MITE_PSRAM_CS_GPIO == 19 || MITE_PSRAM_CS_GPIO == 47))
#error "The PSRAM's chip select needs an RP2350 GPIO with the XIP_CS1 function: 0, 8, 19 or 47"
#endif

#if defined(MITE_I2S_DATA_GPIO) && defined(MITE_PWM_AUDIO_GPIOS)
// PWM may share I2S's clocks, whose fast, regular toggling its filter removes, but not its data, which
// would be heard, and which is held low while PWM plays
static_assert(I2S_DATA_GPIO != PWM_AUDIO_GPIOS[0] && I2S_DATA_GPIO != PWM_AUDIO_GPIOS[1], "PWM audio can't use the I2S data GPIO");
#endif

// All of the board's GPIOs, or ~0 if two functions that a build may use at once share one. A build
// has one video output and plays one audio output at a time, so the video outputs may share GPIOs, as
// may I2S and PWM, and the light gun test LED (composite only) and the other video outputs. HDMI and
// I2S or PWM may too, on a board whose HDMI builds play sound over HDMI only.
static constexpr u64 BOARD_GPIOS = [] {
    // The outputs a function is for, a bit each: 0 if it is in every build
    struct Builds final
    {
        u32 video;
        u32 audio;
    };
    [[maybe_unused]] constexpr u32 VIDEO_HDMI = 1, VIDEO_COMPOSITE = 2, VIDEO_LCD = 4;
    [[maybe_unused]] constexpr u32 AUDIO_HDMI = 1, AUDIO_I2S = 2, AUDIO_PWM = 4;
    constexpr Builds ALWAYS = {0, 0};
    struct Use final
    {
        u64 mask;
        Builds builds;
    };
    Use uses[16] = {};
    u32 count = 0;
    u64 all = 0;
    bool fine = true;
    // Whether no build has both (a 0 is in every build)
    auto apart = [](u32 a, u32 b) {
        return a != 0 && b != 0 && (a & b) == 0;
    };
    // A function's GPIOs: each only once, unless shared, as the NES gamepads' clock and latch may be
    auto use = [&](Builds builds, std::initializer_list<u32> gpios, u64 shared = 0) {
        u64 mask = shared;
        for (u32 gpio : gpios) {
            fine = fine && gpio < NUM_BANK0_GPIOS && (mask >> gpio & 1) == 0;
            mask |= gpio < 64 ? 1ull << gpio : 0;
        }
        fine = fine && (shared >> NUM_BANK0_GPIOS) == 0;
        for (u32 i = 0; i < count; i++) {
            bool never_together = apart(builds.video, uses[i].builds.video) || apart(builds.audio, uses[i].builds.audio);
            fine = fine && ((uses[i].mask & mask) == 0 || never_together);
        }
        uses[count++] = {mask, builds};
        all |= mask;
    };
#ifdef MITE_HDMI_LANE_GPIOS
#ifdef MITE_HDMI_AUDIO_ONLY
    constexpr Builds HDMI = {VIDEO_HDMI, AUDIO_HDMI};
#else
    constexpr Builds HDMI = {VIDEO_HDMI, 0};
#endif
    use(HDMI, {HDMI_LANE_GPIOS[0], HDMI_LANE_GPIOS[0] + 1, HDMI_LANE_GPIOS[1], HDMI_LANE_GPIOS[1] + 1, HDMI_LANE_GPIOS[2], HDMI_LANE_GPIOS[2] + 1, HDMI_CLOCK_GPIO, HDMI_CLOCK_GPIO + 1});
#ifdef MITE_HDMI_DDC_GPIOS
    use(HDMI, {HDMI_DDC_GPIOS[0], HDMI_DDC_GPIOS[1]});
#endif
#endif
#ifdef MITE_COMPOSITE_GPIO_BASE
    use({VIDEO_COMPOSITE, 0}, {COMPOSITE_GPIO_BASE, COMPOSITE_GPIO_BASE + 1, COMPOSITE_GPIO_BASE + 2, COMPOSITE_GPIO_BASE + 3, COMPOSITE_GPIO_BASE + 4});
#endif
#ifdef MITE_LCD_GPIOS
    use({VIDEO_LCD, 0}, {LCD.clock, LCD.out, LCD.in, LCD.select, LCD.data_command, LCD.reset});
#endif
#ifdef MITE_I2S_DATA_GPIO
    use({0, AUDIO_I2S}, {I2S_DATA_GPIO, I2S_CLOCK_GPIO, I2S_CLOCK_GPIO + 1});
#endif
#ifdef MITE_TLV320_GPIOS
    // Its I2C may be HDMI's DDC lines, the same bus
#ifdef MITE_HDMI_DDC_GPIOS
    constexpr bool ON_DDC = TLV320_GPIOS[0] == HDMI_DDC_GPIOS[1] && TLV320_GPIOS[1] == HDMI_DDC_GPIOS[0];
#else
    constexpr bool ON_DDC = false;
#endif
    if (!ON_DDC) {
        use({0, AUDIO_I2S}, {TLV320_GPIOS[0], TLV320_GPIOS[1]});
    }
#endif
#ifdef MITE_PWM_AUDIO_GPIOS
    use({0, AUDIO_PWM}, {PWM_AUDIO_GPIOS[0], PWM_AUDIO_GPIOS[1]});
#endif
    if (SD_CARD) {
        use(ALWAYS, {SD_CARD->clock, SD_CARD->out, SD_CARD->in, SD_CARD->select}, SD_CARD->unused);
    }
    if (!NES_GAMEPADS.empty()) {
        u64 shared = 0;
        for (const NesGamepadGpios& gamepad : NES_GAMEPADS) {
            shared |= gpio_mask(gamepad.clock, gamepad.latch);
        }
        for (const NesGamepadGpios& gamepad : NES_GAMEPADS) {
            use(ALWAYS, {gamepad.data}, shared);
            shared = 0;
        }
    }
#ifdef MITE_LIGHT_GUN_SENSOR_GPIO
    if (LIGHT_GUN_TRIGGER_HAS_DEDICATED_PIN) {
        use(ALWAYS, {LIGHT_GUN_SENSOR_GPIO, LIGHT_GUN_TRIGGER_GPIO});
    } else {
        use(ALWAYS, {LIGHT_GUN_SENSOR_GPIO});
    }
#endif
#ifdef MITE_LIGHT_GUN_TEST_LED_GPIO
    use({VIDEO_COMPOSITE, 0}, {LIGHT_GUN_TEST_LED_GPIO});
#endif
#ifdef MITE_PIO_USB_GPIO
    use(ALWAYS, {PIO_USB_GPIO, PIO_USB_GPIO + 1});
#ifdef MITE_PIO_USB_POWER_GPIO
    use(ALWAYS, {PIO_USB_POWER_GPIO});
#endif
#endif
#ifdef MITE_PSRAM_CS_GPIO
    use(ALWAYS, {PSRAM_CS_GPIO});
#endif
#ifdef RESET_GPIO
    use(ALWAYS, {RESET_GPIO});
#endif
    return fine ? all : ~0ull;
}();
static_assert(BOARD_GPIOS != ~0ull, "two functions share a GPIO, or one the chip doesn't have");

MITE_COLD void board_start()
{
#ifdef RESET_GPIO
    gpio_init(RESET_GPIO); // low
    gpio_set_dir(RESET_GPIO, GPIO_OUT);
#endif
#ifdef PICO_SMPS_MODE_PIN
    // High takes the 3.3 V regulator out of power-save mode, so that its output ripples less. Some SDK
    // board headers name a GPIO that the board wires to something else.
    if constexpr ((BOARD_GPIOS >> PICO_SMPS_MODE_PIN & 1) == 0) {
#if defined(RASPBERRYPI_PICO) || defined(RASPBERRYPI_PICO2)
        // On a Pico W or Pico 2 W, the GPIO powers the Wi-Fi chip, which has the regulator's mode pin.
        // There, GPIO25 low disconnects VSYS / 3 from GPIO29, which then reads near 0 V. A Pico powered
        // through its 3V3 pin reads near 0 V too and is skipped, which is fine: its regulator is off.
        gpio_init(25);
        gpio_set_dir(25, GPIO_OUT); // low
        adc_init();
        adc_gpio_init(PICO_VSYS_PIN);
        adc_select_input(PICO_VSYS_PIN - ADC_BASE_PIN);
        if (adc_read() < 310) { // 0.25 V
            return;
        }
#endif
        gpio_init(PICO_SMPS_MODE_PIN);
        gpio_put(PICO_SMPS_MODE_PIN, true);
        gpio_set_dir(PICO_SMPS_MODE_PIN, GPIO_OUT);
    }
#endif
}

} // namespace mite
