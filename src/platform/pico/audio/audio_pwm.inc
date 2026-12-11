#pragma once

namespace mite {

// PWM on the left pin, a channel A, and the right one, a channel B: a slice's two channels, or else two
// slices run in step. The same samples on both, for an analog filter to smooth. The right pin's pulses
// end where the left's begin: near silence, the current the buffer draws from its supply stays level
// rather than switching at the carrier, which would otherwise reach the shared ground.
// A slice has no FIFO: the line IRQ fills a ring of levels, which the DMA sends one per period.
static constexpr u32 PWM_LEFT_GPIO = PWM_AUDIO_GPIOS[0];
static constexpr u32 PWM_RIGHT_GPIO = PWM_AUDIO_GPIOS[1];
static_assert(PWM_LEFT_GPIO % 2 == 0 && PWM_RIGHT_GPIO % 2 == 1, "PWM audio's left GPIO must be even (a channel A), its right one odd (B)");
// As the SDK's PWM_GPIO_SLICE_NUM()
static constexpr u32 pwm_slice(u32 gpio)
{
    return gpio < 32 ? gpio / 2 % 8 : 8 + gpio / 2 % 4;
}
static constexpr u32 PWM_SLICES[2] = {pwm_slice(PWM_LEFT_GPIO), pwm_slice(PWM_RIGHT_GPIO)};
static constexpr u32 PWM_SLICE_COUNT = PWM_SLICES[0] == PWM_SLICES[1] ? 1 : 2; // the first ones in PWM_SLICES
static constexpr u32 PERIODS_PER_SAMPLE = 3;
// Over 3 composite lines, in whole samples: a sample's words never wrap
static constexpr u32 WORDS = 10 * PERIODS_PER_SAMPLE;
// The level of silence (half the period), reached from low (as the pins start) over a moment, slowly
// enough that the output coupling capacitor charging makes no pop, and left the same way before the
// pins are released
static constexpr u32 RAMP_FEEDS = 4096;
static constexpr u32 RAMP_DOWN = 1u << 31; // in ramp: down to low, which then stays

struct PwmOutput final
{
    u32 write; // to words
    u32 level; // the last one sent, repeated while the queue is dry
    u32 remainder; // rounding carried to the next period, which moves its error above the audio
    volatile u32 ramp; // feeds left to the middle level, or to low with RAMP_DOWN
    u32 period; // in system clock cycles
    u32 data_channels[PWM_SLICE_COUNT]; // per slice
    u32 control_channels[PWM_SLICE_COUNT];
    const u32* words_start; // read by the control channels
    bool playing; // since the queue last reached the target
    u32 words[WORDS]; // the levels of the channels, as a slice's compare register (A left, B right)
};

static PwmOutput MITE_OUTPUT_BSS pwm;

// 800 samples per output frame, rounded: nudging the queue covers the difference
MITE_COLD static u32 pwm_period()
{
    return (output_timing().frame_cycles + SAMPLES_PER_FRAME * PERIODS_PER_SAMPLE / 2) / (SAMPLES_PER_FRAME * PERIODS_PER_SAMPLE);
}

MITE_COLD static void pwm_start()
{
#if MITE_FEATURE_AUDIO_I2S
    // With its data low, a DAC clocked by PWM on shared pins plays silence
    gpio_init(I2S_DATA_GPIO);
    gpio_set_dir(I2S_DATA_GPIO, GPIO_OUT);
#endif
    auto& a = pwm;
    memset(&a, 0, sizeof(a));
    a.ramp = RAMP_FEEDS;
    a.period = pwm_period();
    a.words_start = a.words;

    pwm_config config = pwm_get_default_config();
    pwm_config_set_wrap(&config, a.period - 1);
    pwm_config_set_output_polarity(&config, false, true);
    // both low: inverted, the right level is the period minus the left
    for (u32 i = 0; i < WORDS; i++) {
        a.words[i] = a.period << 16;
    }
    for (u32 i = 0; i < PWM_SLICE_COUNT; i++) {
        pwm_init(PWM_SLICES[i], &config, false);
        pwm_hw->slice[PWM_SLICES[i]].cc = a.period << 16;
    }

    // Per slice, a data channel sends the words and chains to a control channel, which restarts it.
    // The slices start together, so that their data channels stay in step.
    for (u32 i = 0; i < PWM_SLICE_COUNT; i++) {
        u32 data_channel = a.data_channels[i] = dma_claim_unused_channel(true);
        u32 control_channel = a.control_channels[i] = dma_claim_unused_channel(true);
        dma_channel_config data = dma_channel_get_default_config(data_channel);
        channel_config_set_dreq(&data, pwm_get_dreq(PWM_SLICES[i]));
        channel_config_set_chain_to(&data, control_channel);
        dma_channel_configure(data_channel, &data, &pwm_hw->slice[PWM_SLICES[i]].cc, a.words, WORDS, false);
        dma_channel_config control = dma_channel_get_default_config(control_channel);
        channel_config_set_read_increment(&control, false);
        dma_channel_configure(control_channel, &control, &dma_hw->ch[data_channel].al3_read_addr_trig, &a.words_start, 1, true);
    }
    hw_set_bits(&pwm_hw->en, 1u << PWM_SLICES[0] | 1u << PWM_SLICES[1]);
    // The pins once the slices run: until a slice has counted, it holds its outputs as they were, low
    // after a reset, which the inversion turns high on the right pin
    gpio_set_function(PWM_LEFT_GPIO, GPIO_FUNC_PWM);
    gpio_set_function(PWM_RIGHT_GPIO, GPIO_FUNC_PWM);
}

// While PWM plays, waits as the level ramps down to low (after any ramp up, which the feed counts down)
MITE_COLD static void pwm_ramp_down()
{
    while (pwm.ramp != 0) {
        __wfe();
    }
    pwm.ramp = RAMP_DOWN | RAMP_FEEDS;
    while (pwm.ramp != RAMP_DOWN) {
        __wfe();
    }
}

// The levels in the ring keep the old period until refilled, a fraction of a percent off.
MITE_COLD static void pwm_set_rate()
{
    pwm.period = pwm_period();
    for (u32 i = 0; i < PWM_SLICE_COUNT; i++) {
        pwm_set_wrap(PWM_SLICES[i], (u16)(pwm.period - 1));
    }
}

// Releases the pins
MITE_COLD static void pwm_stop()
{
    auto& a = pwm;
    hw_clear_bits(&pwm_hw->en, 1u << PWM_SLICES[0] | 1u << PWM_SLICES[1]);
    for (u32 i = 0; i < PWM_SLICE_COUNT; i++) {
        // the control channel first, or it would restart the data channel
        for (u32 channel : {a.control_channels[i], a.data_channels[i]}) {
            dma_channel_cleanup(channel);
            dma_channel_unclaim(channel);
        }
    }
    gpio_deinit(PWM_LEFT_GPIO);
    gpio_deinit(PWM_RIGHT_GPIO);
#if MITE_FEATURE_AUDIO_I2S
    gpio_deinit(I2S_DATA_GPIO);
#endif
}

// Fills the words up to the one the DMA reads next, a sample's at a time.
static void MITE_NEVER_INLINE __attribute__((section(".audio_slot.pwm"))) pwm_feed()
{
    auto& a = pwm;
    auto& q = audio_queue;
    u32 read = q.read.load(std::memory_order_relaxed);
    u32 written = q.written.load(std::memory_order_acquire);
    u32 write = a.write;
    u32 level = a.level;
    u32 remainder = a.remainder;
    u32 period = a.period;
    // in periods times 65536 (no overflow: gain <= 65536, period < 65536)
    s32 scale = (s32)(((u32)audio_output.gain * period) >> 16);
    u32 middle = period << 15; // in periods times 65536
    u32 sent = (dma_hw->ch[a.data_channels[0]].read_addr - reinterpret_cast<uintptr_t>(a.words)) / sizeof(u32);
    if (u32 ramp = a.ramp; ramp != 0) {
        u32 left = ramp & ~RAMP_DOWN;
        left -= left != 0;
        a.ramp = left | (ramp & RAMP_DOWN);
        u32 step = left * (middle / RAMP_FEEDS);
        level = (ramp & RAMP_DOWN) != 0 ? step : middle - step;
        a.playing = false;
    } else {
        a.playing = a.playing || (s32)(written - read) >= audio_target();
    }
    u32 end = a.playing ? written : read;
    u32* out = a.words + write;
    s32 room = (s32)(sent - write) - 1;
    room += room < 0 ? (s32)WORDS : 0;
    for (; room >= (s32)PERIODS_PER_SAMPLE; room -= PERIODS_PER_SAMPLE) {
        if (read != end) {
            level = (u32)(q.samples[read & (AUDIO_QUEUE_SIZE - 1)] * scale) + middle;
            read++;
        } else if (a.playing) {
            a.playing = false;
            audio_output.underruns++;
        }
        for (u32 i = 0; i < PERIODS_PER_SAMPLE; i++) {
            remainder += level;
            u32 count = remainder >> 16;
            remainder &= 0xFFFF;
            out[i] = (period << 16) + count - (count << 16);
        }
        out += PERIODS_PER_SAMPLE;
        if (out == a.words + WORDS) {
            out = a.words;
        }
    }
    a.write = (u32)(out - a.words);
    a.level = level;
    a.remainder = remainder;
    q.read.store(read, std::memory_order_release);
}

} // namespace mite
