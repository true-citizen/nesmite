#include <platform/mcu/audio/audio_output.hpp>
#include <base/log.hpp>
#include <platform/mcu/video/output_common.hpp>
#include <platform/pico/board.hpp>
#include <hardware/gpio.h>
#include <hardware/sync.h>
#include <pico/time.h>
#include <cstring>
#if MITE_FEATURE_AUDIO_I2S
#include <audio_i2s.pio.h>
#include <hardware/pio.h>
#ifdef MITE_TLV320_GPIOS
#include <hardware/i2c.h>
#endif
#endif
#if MITE_FEATURE_AUDIO_PWM
#include <hardware/dma.h>
#include <hardware/pwm.h>
#endif

#if MITE_FEATURE_AUDIO_I2S
#ifdef MITE_TLV320_GPIOS
#include "tlv320.inc"
#endif
#include "audio_i2s.inc"
#endif
#if MITE_FEATURE_AUDIO_PWM
#include "audio_pwm.inc"
#endif

namespace mite {

AudioOutputState MITE_OUTPUT_BSS audio_output;

// The code of each output in flash, and the slot in scratch X where the one playing runs
// (section_extra_post_scratch.incl)
extern "C" byte __audio_slot[];
#if MITE_FEATURE_AUDIO_HDMI
extern "C" const byte __load_start_audio_slot_hdmi[], __load_stop_audio_slot_hdmi[];
#endif
#if MITE_FEATURE_AUDIO_I2S
extern "C" const byte __load_start_audio_slot_i2s[], __load_stop_audio_slot_i2s[];
#endif
#if MITE_FEATURE_AUDIO_PWM
extern "C" const byte __load_start_audio_slot_pwm[], __load_stop_audio_slot_pwm[];
#endif

// Only the output playing holds its hardware and GPIOs, so the I2S clocks and PWM can share pins.
MITE_COLD bool audio_output_select(AudioOutput output)
{
    auto& a = audio_output;
    auto path = (AudioPath)(output + 1);
    AudioPath playing = a.playing.load(std::memory_order_relaxed);
    if (path == playing) {
#if MITE_FEATURE_AUDIO_I2S && defined(MITE_TLV320_GPIOS)
        if (playing == AUDIO_PATH_I2S) {
            tlv320_check_headphones();
        }
#endif
        return true;
    }
#if MITE_FEATURE_AUDIO_PWM
    if (playing == AUDIO_PATH_PWM) {
        pwm_ramp_down();
    }
#endif
    // None while switching: a line IRQ may still be running the code in the slot
    a.playing.store(AUDIO_PATH_NONE);
    if (playing != AUDIO_PATH_NONE) {
        u32 line = output_line_count();
        while (output_line_count() - line < 2) {
            __wfe();
        }
    }
    switch (playing) {
#if MITE_FEATURE_AUDIO_I2S
    case AUDIO_PATH_I2S:
        i2s_stop();
        break;
#endif
#if MITE_FEATURE_AUDIO_PWM
    case AUDIO_PATH_PWM:
        pwm_stop();
        break;
#endif
    default:
        break;
    }
    bool started = true;
#if MITE_FEATURE_AUDIO_HDMI || MITE_FEATURE_AUDIO_I2S || MITE_FEATURE_AUDIO_PWM
    // Only the output playing has its code in RAM
    auto load = [](const byte* start, const byte* stop) {
        memcpy(__audio_slot, start, stop - start);
        __dsb();
        __isb();
    };
#endif
    switch (path) {
#if MITE_FEATURE_AUDIO_HDMI
    case AUDIO_PATH_HDMI:
        load(__load_start_audio_slot_hdmi, __load_stop_audio_slot_hdmi);
        break;
#endif
#if MITE_FEATURE_AUDIO_I2S
    case AUDIO_PATH_I2S:
        load(__load_start_audio_slot_i2s, __load_stop_audio_slot_i2s);
        started = i2s_start();
        break;
#endif
#if MITE_FEATURE_AUDIO_PWM
    case AUDIO_PATH_PWM:
        load(__load_start_audio_slot_pwm, __load_stop_audio_slot_pwm);
        pwm_start();
        break;
#endif
    default:
        break;
    }
#if MITE_FEATURE_AUDIO_I2S
    // With its data low, a DAC clocked by PWM on shared pins plays silence.
    if (path != AUDIO_PATH_I2S) {
        gpio_init(I2S_DATA_GPIO);
        gpio_set_dir(I2S_DATA_GPIO, GPIO_OUT);
    }
#endif
    a.playing.store(path, std::memory_order_release);
    return started;
}

void MITE_NEVER_INLINE __scratch_x("audio") audio_output_feed()
{
    switch (audio_output.playing.load(std::memory_order_relaxed)) {
#if MITE_FEATURE_AUDIO_I2S
    case AUDIO_PATH_I2S:
        i2s_feed();
        break;
#endif
#if MITE_FEATURE_AUDIO_PWM
    case AUDIO_PATH_PWM:
        pwm_feed();
        break;
#endif
    default:
        break;
    }
}

MITE_COLD void audio_output_hold()
{
#if MITE_FEATURE_AUDIO_I2S
    if (audio_output.playing.load(std::memory_order_relaxed) == AUDIO_PATH_I2S) {
        i2s_hold();
    }
#endif
}

MITE_COLD void audio_output_timing_changed()
{
    switch (audio_output.playing.load(std::memory_order_relaxed)) {
#if MITE_FEATURE_AUDIO_I2S
    case AUDIO_PATH_I2S:
        i2s_set_rate();
        break;
#endif
#if MITE_FEATURE_AUDIO_PWM
    case AUDIO_PATH_PWM:
        pwm_set_rate();
        break;
#endif
    default:
        break;
    }
}

void audio_output_set_gain(u32 gain)
{
    audio_output.gain = (s32)gain;
}

u32 audio_underruns()
{
    return audio_output.underruns;
}

} // namespace mite
