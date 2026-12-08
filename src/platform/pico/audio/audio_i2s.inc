#pragma once

namespace mite {

// I2S to a DAC that makes its own clock from the bit clock (UDA1334A, PCM5102A): 16 bits per channel,
// the same samples on both, at the output's rate. In pio1, as HDMI fills pio0 and composite video sets
// pio0's window of GPIOs. On the RP2040, in pio0, leaving pio1 to PIO-USB.
#if NUM_PIOS == 2
static pio_hw_t* const I2S_PIO = pio0;
static constexpr u32 I2S_SM = MITE_FEATURE_COMPOSITE_VIDEO ? 1 : 3;
#else
static pio_hw_t* const I2S_PIO = pio1;
static constexpr u32 I2S_SM = 0;
#endif
static_assert(I2S_DATA_GPIO < 32 && I2S_CLOCK_GPIO + 1 < 32, "I2S GPIOs must be in the PIO's default window, below 32");

struct I2sOutput final
{
    u32 word; // the last one sent, repeated while the queue is dry: the DAC needs its clocks
    u32 offset; // of the program in the PIO
    bool playing; // since the queue last reached the target
};

static I2sOutput MITE_OUTPUT_BSS i2s;

// 800 samples per output frame (of 2 cycles per bit, 32 bits), as a clock divider times 256
MITE_COLD static u32 i2s_divider()
{
    return (u32)(((u64)output_timing().frame_cycles * 256 + SAMPLES_PER_FRAME * 32) / (SAMPLES_PER_FRAME * 64));
}

// Releases the clocks (audio_output_select() holds the data low)
MITE_COLD static void i2s_stop()
{
    hw_clear_bits(&I2S_PIO->ctrl, 1u << I2S_SM);
    pio_remove_program(I2S_PIO, &audio_i2s_program, i2s.offset);
    gpio_deinit(I2S_CLOCK_GPIO);
    gpio_deinit(I2S_CLOCK_GPIO + 1);
#ifdef MITE_TLV320_GPIOS
    tlv320_stop();
#endif
}

// False if the DAC didn't answer: I2S then plays on, silent, so that the queue drains as usual
MITE_COLD static bool i2s_start()
{
    memset(&i2s, 0, sizeof(i2s));
    PIO pio = I2S_PIO;
    u32 offset = pio_add_program(pio, &audio_i2s_program);
    i2s.offset = offset;
    pio_sm_set_consecutive_pindirs(pio, I2S_SM, I2S_DATA_GPIO, 1, true);
    pio_sm_set_consecutive_pindirs(pio, I2S_SM, I2S_CLOCK_GPIO, 2, true);
    for (u32 gpio : {I2S_DATA_GPIO, I2S_CLOCK_GPIO, I2S_CLOCK_GPIO + 1}) {
        pio_gpio_init(pio, gpio);
    }
    pio_sm_config config = audio_i2s_program_get_default_config(offset);
    sm_config_set_out_pins(&config, I2S_DATA_GPIO, 1);
    sm_config_set_sideset_pins(&config, I2S_CLOCK_GPIO);
    sm_config_set_out_shift(&config, false, true, 32);
    sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_TX);
    u32 divider = i2s_divider();
    sm_config_set_clkdiv_int_frac8(&config, (u16)(divider >> 8), (u8)divider);
    pio_sm_init(pio, I2S_SM, offset + audio_i2s_offset_entry_point, &config);
    hw_set_bits(&pio->ctrl, 1u << I2S_SM); // atomic: the video shares the register
#ifdef MITE_TLV320_GPIOS
    if (!tlv320_start()) {
        tlv320_stop();
        return false;
    }
#endif
    return true;
}

MITE_COLD static void i2s_set_rate()
{
    u32 divider = i2s_divider();
    pio_sm_set_clkdiv_int_frac8(I2S_PIO, I2S_SM, (u16)(divider >> 8), (u8)divider);
}

// From core 0, while the line IRQ pauses (a write to a full FIFO is dropped)
MITE_COLD static void i2s_hold()
{
    while (!pio_sm_is_tx_fifo_full(I2S_PIO, I2S_SM)) {
        I2S_PIO->txf[I2S_SM] = i2s.word;
    }
}

// Its FIFO holds 8 samples, over 2 of composite's lines.
static void MITE_NEVER_INLINE __attribute__((section(".audio_slot.i2s"))) i2s_feed()
{
    auto& a = i2s;
    auto& q = audio_queue;
    u32 read = q.read.load(std::memory_order_relaxed);
    u32 written = q.written.load(std::memory_order_acquire);
    s32 gain = audio_output.gain;
    a.playing = a.playing || (s32)(written - read) >= audio_target();
    while (!pio_sm_is_tx_fifo_full(I2S_PIO, I2S_SM)) {
        if (a.playing && read != written) {
            u32 sample = (u16)((q.samples[read & (AUDIO_QUEUE_SIZE - 1)] * gain) >> 16);
            read++;
            a.word = sample | (sample << 16);
        } else if (a.playing) {
            a.playing = false;
            audio_output.underruns++;
        }
        I2S_PIO->txf[I2S_SM] = a.word;
    }
    q.read.store(read, std::memory_order_release);
}

} // namespace mite
