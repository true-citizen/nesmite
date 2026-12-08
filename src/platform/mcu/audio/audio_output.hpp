#pragma once

#include <platform/mcu/audio/audio_queue.hpp>
#include <ui/settings.hpp>
#include <atomic>

namespace mite {

// The output playing the audio queue (audio_queue.hpp): HDMI, in its data islands, or I2S or PWM.
// Once dry, an output holds its level until the queue is back at its target.

// The output whose code is in the audio slot, which core 1 runs: none (as zeroed) until one is
// selected, and while switching
enum AudioPath : u8
{
    AUDIO_PATH_NONE,
    AUDIO_PATH_HDMI,
    AUDIO_PATH_I2S,
    AUDIO_PATH_PWM,
};
static_assert(AUDIO_PATH_HDMI == AUDIO_OUTPUT_HDMI + 1 && AUDIO_PATH_I2S == AUDIO_OUTPUT_I2S + 1 && AUDIO_PATH_PWM == AUDIO_OUTPUT_PWM + 1);

struct AudioOutputState final
{
    volatile s32 gain; // times 65536
    u32 underruns;
    std::atomic<AudioPath> playing;
};

extern AudioOutputState audio_output;

// Once per frame, on core 0, with the video output running. The queue keeps its samples. Returns false
// if the output's DAC didn't answer: the output then plays on, silent, until another is selected.
// While a TLV320 codec plays, it also checks whether headphones are plugged in.
bool audio_output_select(AudioOutput output);

// From the video output's line IRQ, at most about 64 us apart: feeds I2S or PWM, if playing.
void audio_output_feed();

// On core 0 while core 1 restarts its output, repeatedly: I2S repeats its last sample, so that the DAC
// keeps its clocks and a codec its setup. The PWM DMA repeats its ring meanwhile.
void audio_output_hold();

// Once core 1 runs its output at another timing: I2S and PWM follow its rate.
void audio_output_timing_changed();

// Whether the HDMI islands carry the audio
MITE_ALWAYS_INLINE bool hdmi_audio_playing()
{
    return audio_output.playing.load(std::memory_order_relaxed) == AUDIO_PATH_HDMI;
}

} // namespace mite
