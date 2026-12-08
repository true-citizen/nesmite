#include <base/assert.hpp>
#include <base/min_max.hpp>
#include <emu/apu_bus.hpp>
#include <emu/apu_emu.hpp>
#include <emu/apu_mapper.hpp>
#include <emu/apu_square.hpp>
#include <emu/dma.hpp>
#include <emu/emu_internal.hpp>
#include <emu/mapper/mapper.hpp>
#include <emu/serializer.hpp>
#include <bit>
#include <cstring>
#include <type_traits>

namespace mite {

// Times are absolute CPU cycles. A deadline handler at cycle T runs before the memory access in CPU
// cycles, after it in DMA cycles.

static constexpr u8 APU_PENDING_FRAME_WRITE = 0x01;
static constexpr u8 APU_PENDING_FRAME_IRQ_CLEAR = 0x02;
static constexpr u8 APU_PENDING_DMC_START = 0x04;
static constexpr u8 APU_PENDING_DMC_DISABLE = 0x08;
static constexpr u8 APU_PENDING_LENGTH_WRITE = 0x10;

static constexpr MITE_HOT_RODATA_ALONE u16 FRAME_STEP_CYCLES[2][6] = {{7457, 14913, 22371, 29828, 29829, 29830}, {7457, 14913, 22371, 29829, 37281, 37282}};
static constexpr MITE_HOT_RODATA_ALONE u8 FRAME_STEP_TICK[6] = {1, 2, 1, 0, 2, 0}; // 1: quarter frame, 2: half frame (both modes)
static constexpr MITE_HOT_RODATA_ALONE u16 NOISE_PERIODS[16] = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
static constexpr MITE_HOT_RODATA_ALONE u16 DMC_PERIODS[16] = {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54};
static constexpr MITE_HOT_RODATA_ALONE u8 TRIANGLE_SEQUENCE[32] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
constexpr MITE_HOT_RODATA_ALONE u8 LENGTH_TABLE[32] = {10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14, 12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
constexpr MITE_HOT_RODATA_ALONE u8 DUTY_SEQUENCES[4][8] = {{0, 1, 0, 0, 0, 0, 0, 0}, {0, 1, 1, 0, 0, 0, 0, 0}, {0, 1, 1, 1, 1, 0, 0, 0}, {1, 0, 0, 1, 1, 1, 1, 1}};
constexpr MITE_HOT_RODATA_ALONE u8 DUTY_STEPS[4][8] = {{1, 1, 7, 6, 5, 4, 3, 2}, {1, 2, 1, 6, 5, 4, 3, 2}, {1, 4, 3, 2, 1, 4, 3, 2}, {1, 2, 1, 6, 5, 4, 3, 2}};

struct LengthCounter final
{
    u8 counter;
    u8 reload_value; // pending load (0 if none), ignored if a clock changed the counter meanwhile
    u8 previous_counter;
    bool halt;
    bool new_halt;
    bool enabled;
};

struct Sweep final
{
    u8 ctrl; // $4001/$4005
    u8 divider; // counts down from P+1
    bool reload;
};

// saved as a whole
struct Apu final
{
    u8 triangle_ctrl; // $4008: control flag, linear counter reload value
    u8 triangle_linear_counter;
    bool triangle_linear_reload;
    u8 noise_ctrl; // $400E: mode, period index
    u8 pending;
    u8 frame_step;
    u8 frame_step_mode; // 0: 4-step, 1: 5-step
    u8 frame_write_value;
    bool frame_inhibit_irq;
    bool frame_irq_flag;
    u8 dmc_read_buffer;
    u8 dmc_shift_register;
    u8 dmc_bits_remaining;
    u8 dmc_level;
    bool dmc_buffer_empty;
    bool dmc_silence;
    bool dmc_irq_enabled;
    bool dmc_loop;
    Sweep sweeps[2];

    u16 square_periods[2]; // timer reload values, rewritten by the sweeps
    u16 triangle_period;
    u16 dmc_period;
    u16 dmc_sample_addr;
    u16 dmc_sample_length;
    u16 dmc_current_addr;
    u16 dmc_bytes_remaining;

    u32 frame_step_time;
    u32 frame_write_time; // valid if APU_PENDING_FRAME_WRITE
    u32 frame_tick_time; // last quarter/half frame clock
    u32 frame_irq_read_time; // valid if APU_PENDING_FRAME_IRQ_CLEAR
    u32 dmc_bit_time; // next output bit
    u32 dmc_start_time; // valid if APU_PENDING_DMC_START
    u32 dmc_disable_time; // valid if APU_PENDING_DMC_DISABLE

    LengthCounter length_counters[4]; // square 1, square 2, triangle, noise
    Envelope envelopes[3]; // square 1, square 2, noise
};

static MITE_HOT_BSS_ALONE Apu apu;

// not saved: derived
MITE_HOT_BSS u32 apu_deadline;
// not saved: only compared within its cycle, and forgotten by resync()
static MITE_HOT_BSS u32 dmc_last_bit_time;

static u32 earliest_deadline()
{
    u32 deadline = apu.frame_step_time;
    auto consider = [&](u32 time) {
        if ((s32)(time - deadline) < 0) {
            deadline = time;
        }
    };
    if (apu.pending & APU_PENDING_FRAME_WRITE) {
        consider(apu.frame_write_time);
    }
    if (apu.pending & APU_PENDING_DMC_DISABLE) {
        consider(apu.dmc_disable_time);
    }
    if (apu.pending & APU_PENDING_DMC_START) {
        consider(apu.dmc_start_time);
    } else if (!apu.dmc_buffer_empty && apu.dmc_bytes_remaining != 0) {
        // the byte boundary empties the buffer and requests a DMA; other boundaries are caught up lazily
        consider(apu.dmc_bit_time + (apu.dmc_bits_remaining - 1) * apu.dmc_period);
    }
    return deadline;
}

static void update_deadline()
{
    apu_deadline = earliest_deadline();
    emu_update_next_event_time();
}

// gated by the length counter
static u8 envelope_volume(u8 channel)
{
    const Envelope& envelope = apu.envelopes[channel == 3 ? 2 : channel];
    if (apu.length_counters[channel].counter == 0) {
        return 0;
    }
    return (envelope.ctrl & 0x10) ? envelope.ctrl & 0x0F : envelope.decay_level;
}

static u16 sweep_target(u8 square)
{
    u16 period = apu.square_periods[square];
    u8 ctrl = apu.sweeps[square].ctrl;
    u16 delta = period >> (ctrl & 0x07);
    // square 1 negates with ones' complement
    return (ctrl & 0x08) ? period - delta - (square == 0) : period + delta;
}

// also while a disabled sweep would overflow
static bool square_muted(u8 square)
{
    return apu.square_periods[square] < 8 || (!(apu.sweeps[square].ctrl & 0x08) && sweep_target(square) > 0x7FF);
}

//
// synthesis
//

// Channels record their level changes as deltas of the two mixer inputs (pulse and TND), box
// filtered: a change at sample position k + f adds 1 - f of it to entry k and f to entry k + 1.
// Frame steps and the drain turn their running sums into samples. Levels are in 1/32 steps of the
// mixer inputs, weighted as in NESdev's formula (a triangle step is 2.75 DMC steps, a noise step
// 1.85). Nothing here affects timing.

static constexpr u32 AUDIO_BUFFER_SIZE = 2048; // a frame at half speed and 48 kHz (1600)
static constexpr u32 DELTA_COUNT = 448; // between frame steps (up to 7458 cycles) at up to 105 kHz
static constexpr u32 POSITION_FRACTION_BITS = 23; // of sample positions, leaving 512 entries
static constexpr u32 DEFAULT_SAMPLES_PER_CYCLE = (u32)((48000ull * 11 << POSITION_FRACTION_BITS) / 19687500); // 48 kHz
static constexpr u32 DEFAULT_CYCLES_PER_SAMPLE = (u32)((19687500ull << 16) / (48000 * 11)); // Q16

static constexpr u8 TRIANGLE_WEIGHT = 88;
static constexpr u8 NOISE_WEIGHT = 59;
static constexpr u8 DMC_WEIGHT = 32;

static constexpr u8 PULSE_INPUT = 0;
static constexpr u8 TND_INPUT = 1;

// Q20, scaled so that the loudest mix (1.00015) and the DC blocker's output stay within 16 bits
struct MixTables final
{
    s32 pulse[32]; // by square steps (0-30)
    s32 tnd[198]; // by DMC steps (0-196)
};

static constexpr MITE_HOT_RODATA_ALONE MixTables MIX_TABLES = [] {
    constexpr double SCALE = 0.999 * (1 << 20);
    MixTables tables = {};
    for (int i = 1; i < 32; i++) {
        tables.pulse[i] = (s32)(95.88 / (8128.0 / i + 100) * SCALE + 0.5);
    }
    for (int i = 1; i < 198; i++) {
        tables.tnd[i] = (s32)(159.79 / (22638.0 / i + 100) * SCALE + 0.5);
    }
    return tables;
}();

// expansion audio, Q20 per level: a full-volume square about 1.4 times as loud as the APU's,
// between the consoles where they're about equal and those where the cart's is twice as loud
static constexpr s32 EXPANSION_GAIN = MIX_TABLES.pulse[15] / (11 * SQUARE_WEIGHT);

// not saved: rebuilt on load
struct Synth final
{
    u32 base_time; // at sample position base_fraction of delta entry 0
    u32 base_fraction;
    u32 samples_per_cycle;
    u32 cycles_per_sample; // Q16
    u32 next_samples_per_cycle; // applied at the next drain
    u32 next_cycles_per_sample;
    s32 pulse_sum; // of the drained deltas
    s32 tnd_sum;
    s32 expansion_sum;
    s32 last_mix; // DC blocker
    s32 last_filtered;
    SynthChannel channels[4]; // square 1, square 2, triangle, noise
    u16 dmc_output;
    u16 sample_count; // mixed since the drain
    u16 expansion_samples; // entries given out by apu_expansion_samples()
};

static MITE_HOT_DATA Synth synth = {
    .samples_per_cycle = DEFAULT_SAMPLES_PER_CYCLE,
    .cycles_per_sample = DEFAULT_CYCLES_PER_SAMPLE,
    .next_samples_per_cycle = DEFAULT_SAMPLES_PER_CYCLE,
    .next_cycles_per_sample = DEFAULT_CYCLES_PER_SAMPLE,
};

// per sample and mixer input; changes up to the mix's next cycle can reach 2 entries past the
// mixed samples
static MITE_HOT_BSS_ALONE s32 deltas[DELTA_COUNT + 3][2];
static MITE_EXPANSION_AUDIO_BSS s32 expansion_deltas[DELTA_COUNT + 3];
static MITE_HOT_BSS_ALONE s16 audio_samples[AUDIO_BUFFER_SIZE];
static MITE_HOT_BSS bool expansion_audio; // the mapper's

MITE_ALWAYS_INLINE static u32 sample_position(u32 time)
{
    MITE_ASSERT((s32)(time - synth.base_time) >= 0);
    MITE_ASSERT((u64)(time - synth.base_time) * synth.samples_per_cycle + synth.base_fraction <= UINT32_MAX);

    return (time - synth.base_time) * synth.samples_per_cycle + synth.base_fraction;
}

MITE_ALWAYS_INLINE static void add_delta(u8 input, u32 time, s32 delta)
{
    u32 position = sample_position(time);
    u32 index = position >> POSITION_FRACTION_BITS;
    s32 late = delta * (s32)((position >> (POSITION_FRACTION_BITS - 16)) & 0xFFFF); // the next sample's part, Q16
    if (index >= DELTA_COUNT) [[unlikely]] {
        // not mixed in time (rate too high)
        index = DELTA_COUNT;
        late = 0;
    }
    deltas[index][input] += delta * 65536 - late;
    deltas[index + 1][input] += late;
}

// Steps a channel's timer up to and including time, with its current settings.
static void catch_up_channel(u8 channel, u32 time)
{
    SynthChannel& ch = synth.channels[channel];
    u32 edge = ch.edge_time;
    u16 position = ch.position;
    u16 output = ch.output;
    // silent stretches only keep the timer's phase, and the sequencer position if it moves
    auto skip = [&](u32 period, u8 sequence_mask) {
        if ((s32)(time - edge) >= 0) {
            u32 steps = (time - edge) / period + 1;
            ch.edge_time = edge + steps * period;
            if (sequence_mask) {
                ch.position = (position + steps) & sequence_mask;
            }
        }
    };
    if (channel < 2) {
        u8 volume = envelope_volume(channel);
        if (volume != 0 && square_muted(channel)) {
            volume = 0;
        }
        catch_up_square(ch, time, 2 * (apu.square_periods[channel] + 1), apu.envelopes[channel].ctrl >> 6, volume, [](u32 change_time, s32 delta) MITE_LAMBDA_ALWAYS_INLINE {
            add_delta(PULSE_INPUT, change_time, delta);
        });
        return;
    }
    if (channel == 2) {
        // halted by the counters (holding its level), or ultrasonic (held at the midpoint)
        u32 period = apu.triangle_period + 1;
        bool running = apu.length_counters[2].counter != 0 && apu.triangle_linear_counter != 0;
        if (!running || period < 3) {
            skip(period, running ? 0x1F : 0);
            return;
        }
        while ((s32)(time - edge) >= 0) {
            position = (position + 1) & 0x1F;
            u16 level = TRIANGLE_WEIGHT * TRIANGLE_SEQUENCE[position];
            add_delta(TND_INPUT, edge, level - output);
            output = level;
            edge += period;
        }
    } else {
        u32 period = NOISE_PERIODS[apu.noise_ctrl & 0x0F];
        u8 volume = envelope_volume(3);
        if (volume == 0) {
            skip(period, 0); // the shift register pauses
            return;
        }
        u32 tap = (apu.noise_ctrl & 0x80) ? 6 : 1;
        s32 loud = NOISE_WEIGHT * volume;
        u32 bits = position; // a 32-bit copy for the loops
        MITE_ASSERT(output == ((bits & 0x01) ? 0 : loud));
        // Up to 15 - tap steps at once (the stop bit) only shift in feedback from bits still in the
        // register.
        u32 stop = 1u << (14 - tap);
        if (period <= 8 && (s32)(time - edge) >= 0) {
            // Too fast to step from change to change: one chunk of up to 15 - tap edges per output
            // sample, which leaves nothing for the loops below. The outputs after edges 0..n-1 are
            // o[j] = loud * !(bit j + 1), at sample position index + fraction + j * spacing. Summed
            // by parts, the next entry's part of their changes is
            // late = (o[n-1] - o[-1]) * fraction + sum of j * (o[j] - o[j-1]) * spacing.
            auto count_ones = [](u32 x) {
#if defined(__riscv_zbb) || defined(__POPCNT__)
                return (u32)std::popcount(x);
#else
                // up to 16 bits, without a libcall (M33; 32-bit masks are immediates there)
                x -= (x >> 1) & 0x55555555;
                x = (x & 0x33333333) + ((x >> 2) & 0x33333333);
                x = (x + (x >> 4)) & 0x0F0F0F0F;
                return (x + (x >> 8)) & 0x1F;
#endif
            };
            u32 shift = period == 4 ? 2 : 3;
            u32 count = ((time - edge) >> shift) + 1; // edges up to time
            u32 sample = sample_position(edge);
            u32 step = period * synth.samples_per_cycle; // below 1
            s32 spacing = (s32)(step >> (POSITION_FRACTION_BITS - 16)) * loud; // Q16, times the level
            u32 edges_per_sample = synth.cycles_per_sample >> (shift + 8); // Q8
            u32 window = 15 - tap;
            edge += count << shift;
            while (count != 0) {
                u32 index = min(sample >> POSITION_FRACTION_BITS, DELTA_COUNT); // see add_delta
                u32 fraction = (sample >> (POSITION_FRACTION_BITS - 16)) & 0xFFFF; // Q16
                // up to the end of the sample (an edge on the boundary adds the same either way)
                u32 edges = (((fraction ^ 0xFFFF) * edges_per_sample) >> 24) + 1;
                edges = min(min(edges, window), count);
                u32 rest = bits >> edges;
                u32 last = rest & 0x01;
                s32 change = (s32)(bits & 0x01) - (s32)last;
                // sum of j * (o[j] - o[j-1]) / loud: the ones among bits 1..n-1, minus (n - 1) * bit n
                s32 weight = (s32)count_ones(bits - (rest << edges)) - change - (s32)(edges * last);
                s32 jump = change * loud;
                s32 late = jump * (s32)fraction + spacing * weight;
                s32(*entries)[2] = &deltas[index];
                entries[0][TND_INPUT] += jump * 65536 - late;
                entries[1][TND_INPUT] += late;
                bits = rest | (((bits ^ (bits >> tap)) << (15 - edges)) & 0x7FFF);
                sample += edges * step;
                count -= edges;
            }
        }
        // From change to change: the next outputs are the register's next bits. The output is
        // derived from bit 0, which keeps the loop within the M33's registers.
        for (;;) {
            // outputs before the next change: the bits from bit 0 that equal their upper neighbor
            u32 unchanged = std::countr_zero((bits ^ (bits >> 1)) | stop);
            u32 change_time = edge + unchanged * period;
            if ((s32)(time - change_time) < 0) {
                break;
            }
            u32 steps = unchanged + 1;
            u32 next = (bits >> steps) | (((bits ^ (bits >> tap)) << (15 - steps)) & 0x7FFF);
            add_delta(TND_INPUT, change_time, ((s32)(bits & 0x01) - (s32)(next & 0x01)) * loud);
            bits = next;
            edge = change_time + period;
        }
        while ((s32)(time - edge) >= 0) {
            bits = (bits >> 1) | (((bits ^ (bits >> tap)) & 0x01) << 14);
            edge += period;
        }
        position = bits;
        output = (bits & 0x01) ? 0 : loud;
    }
    ch.edge_time = edge;
    ch.position = position;
    ch.output = output;
}

// Records the jump of a caught up channel's output after its settings changed.
static void record_channel(u8 channel, u32 time)
{
    SynthChannel& ch = synth.channels[channel];
    u8 input = TND_INPUT;
    u16 level;
    if (channel < 2) {
        input = PULSE_INPUT;
        level = square_muted(channel) ? 0 : square_level(ch, apu.envelopes[channel].ctrl >> 6, envelope_volume(channel));
    } else if (channel == 2) {
        bool running = apu.length_counters[2].counter != 0 && apu.triangle_linear_counter != 0;
        level = (running && apu.triangle_period < 2) ? TRIANGLE_WEIGHT * 15 / 2 : TRIANGLE_WEIGHT * TRIANGLE_SEQUENCE[ch.position];
    } else {
        level = (ch.position & 0x01) ? 0 : NOISE_WEIGHT * envelope_volume(3);
    }
    if (level != ch.output) {
        add_delta(input, time, level - ch.output);
        ch.output = level;
    }
}

static void catch_up_channels(u32 time)
{
    for (u8 i = 0; i < 4; i++) {
        catch_up_channel(i, time);
    }
}

static void record_channels(u32 time)
{
    for (u8 i = 0; i < 4; i++) {
        record_channel(i, time);
    }
}

static void record_dmc(u32 time)
{
    u16 level = DMC_WEIGHT * apu.dmc_level;
    if (level != synth.dmc_output) {
        add_delta(TND_INPUT, time, level - synth.dmc_output);
        synth.dmc_output = level;
    }
}

// Q20
MITE_ALWAYS_INLINE static s32 mix_expansion(s32 expansion_sum)
{
    return ((expansion_sum >> 8) * EXPANSION_GAIN) >> 8;
}

MITE_ALWAYS_INLINE static s32 mix(s32 pulse_sum, s32 tnd_sum)
{
    auto look_up = [](const s32* table, s32 sum) {
        MITE_ASSERT(sum >= 0);
        u32 index = (u32)sum >> 21;
        s32 fraction = (sum >> 5) & 0xFFFF;
        return table[index] + (((table[index + 1] - table[index]) * fraction) >> 16);
    };
    return look_up(MIX_TABLES.pulse, pulse_sum) + look_up(MIX_TABLES.tnd, tnd_sum);
}

template <bool Expansion>
MITE_NEVER_INLINE static void mix_samples_t(u32 time)
{
    u32 position = sample_position(time);
    MITE_ASSERT(position >> POSITION_FRACTION_BITS <= DELTA_COUNT);
    u32 count = min(position >> POSITION_FRACTION_BITS, DELTA_COUNT);
    // not drained in time: overwrite the last samples
    u32 first = min((u32)synth.sample_count, AUDIO_BUFFER_SIZE - count);
    s16* out = audio_samples + first;
    s32 pulse_sum = synth.pulse_sum;
    s32 tnd_sum = synth.tnd_sum;
    s32 expansion_sum = synth.expansion_sum;
    s32 last_mix = synth.last_mix;
    s32 filtered = synth.last_filtered;
    for (u32 i = 0; i < count; i++) {
        pulse_sum += deltas[i][PULSE_INPUT];
        tnd_sum += deltas[i][TND_INPUT];
        deltas[i][PULSE_INPUT] = 0;
        deltas[i][TND_INPUT] = 0;
        s32 value = mix(pulse_sum, tnd_sum);
        if constexpr (Expansion) {
            expansion_sum += expansion_deltas[i];
            expansion_deltas[i] = 0;
            value += mix_expansion(expansion_sum);
        }
        // DC blocker, about 40 Hz at 48 kHz
        filtered = value - last_mix + filtered - ((filtered * 172) >> 15);
        last_mix = value;
        if constexpr (Expansion) {
            out[i] = (s16)clamp<s32>(filtered >> 5, INT16_MIN, INT16_MAX); // may exceed the APU's range
        } else {
            out[i] = (s16)(filtered >> 5);
        }
    }
    // the incomplete samples move to the front
    for (u32 i = 0; i < 3; i++) {
        for (u8 input = 0; input < 2; input++) {
            s32 delta = deltas[count + i][input];
            deltas[count + i][input] = 0;
            deltas[i][input] = delta;
        }
        if constexpr (Expansion) {
            s32 delta = expansion_deltas[count + i];
            expansion_deltas[count + i] = 0;
            expansion_deltas[i] = delta;
        }
    }
    if constexpr (Expansion) {
        synth.expansion_samples = (u16)(max<u32>(synth.expansion_samples, count) - count);
    }
    synth.base_time = time;
    synth.base_fraction = position & ((1u << POSITION_FRACTION_BITS) - 1);
    synth.pulse_sum = pulse_sum;
    synth.tnd_sum = tnd_sum;
    synth.expansion_sum = expansion_sum;
    synth.last_mix = last_mix;
    synth.last_filtered = filtered;
    synth.sample_count = (u16)(first + count);
}

// out of line, keeping the drain small enough to inline
MITE_NEVER_INLINE static void mix_samples_with_expansion(u32 time)
{
    mapper->catch_up_audio(time);
    mix_samples_t<true>(time);
}

// Mixes the samples completed by time. The channels and the DMC must be caught up to time.
MITE_ALWAYS_INLINE static void mix_samples(u32 time)
{
    if (expansion_audio) [[unlikely]] {
        mix_samples_with_expansion(time);
    } else {
        mix_samples_t<false>(time);
    }
}

// Restarts synthesis after a jump in time or state. The DMC and the cart's sound must be caught up.
static void resync(u32 time)
{
    dmc_last_bit_time = time - 1;
    synth.base_time = time;
    synth.base_fraction = 0;
    for (u8 i = 0; i < 4; i++) {
        SynthChannel& ch = synth.channels[i];
        ch.edge_time = time + 1;
        ch.position = i == 3 ? 1 : 0;
        ch.output = 0;
    }
    synth.dmc_output = 0;
    record_channels(time); // for the levels only
    record_dmc(time);
    const SynthChannel* channels = synth.channels;
    synth.samples_per_cycle = synth.next_samples_per_cycle;
    synth.cycles_per_sample = synth.next_cycles_per_sample;
    synth.pulse_sum = (channels[0].output + channels[1].output) * 65536;
    synth.tnd_sum = (channels[2].output + channels[3].output + synth.dmc_output) * 65536;
    synth.expansion_sum = expansion_audio ? mapper->resync_audio(time) * 65536 : 0;
    synth.expansion_samples = 0;
    memset(deltas, 0, sizeof(deltas));
    if (expansion_audio) {
        memset(expansion_deltas, 0, sizeof(expansion_deltas));
    }
    // the jump to the current levels isn't heard
    synth.last_mix = mix(synth.pulse_sum, synth.tnd_sum) + mix_expansion(synth.expansion_sum);
    synth.last_filtered = 0;
}

//
// timing
//

MITE_ALWAYS_INLINE static void apply_length_counter_write(LengthCounter& lc)
{
    if (lc.reload_value) {
        if (lc.counter == lc.previous_counter) {
            lc.counter = lc.reload_value;
        }
        lc.reload_value = 0;
    }
    lc.halt = lc.new_halt;
}

// The channels must be caught up to time - 1.
static void frame_tick(u32 time, bool half_frame)
{
    // no clock on the cycle after a clock
    if (time - apu.frame_tick_time < 2) {
        return;
    }
    apu.frame_tick_time = time;

    for (u8 i = 0; i < 3; i++) {
        clock_envelope(apu.envelopes[i], apu.length_counters[i == 2 ? 3 : i].halt); // the loop flag
    }
    if (apu.triangle_linear_reload) {
        apu.triangle_linear_counter = apu.triangle_ctrl & 0x7F;
    } else if (apu.triangle_linear_counter != 0) {
        apu.triangle_linear_counter--;
    }
    if (!(apu.triangle_ctrl & 0x80)) {
        apu.triangle_linear_reload = false;
    }

    if (half_frame) {
        for (LengthCounter& lc : apu.length_counters) {
            if (lc.counter != 0 && !lc.halt) {
                lc.counter--;
            }
        }
        for (u8 i = 0; i < 2; i++) {
            Sweep& sweep = apu.sweeps[i];
            u8 period = ((sweep.ctrl >> 4) & 0x07) + 1;
            if (--sweep.divider == 0) {
                if ((sweep.ctrl & 0x80) && (sweep.ctrl & 0x07) && !square_muted(i)) {
                    apu.square_periods[i] = sweep_target(i);
                }
                sweep.divider = period;
            }
            if (sweep.reload) {
                sweep.divider = period;
                sweep.reload = false;
            }
        }
    }
    record_channels(time);
}

static void apply_frame_write(u32 time)
{
    apu.pending &= ~APU_PENDING_FRAME_WRITE;
    apu.frame_step_mode = apu.frame_write_value >> 7;
    apu.frame_step = 0;
    apu.frame_step_time = time + FRAME_STEP_CYCLES[0][0];
    if (apu.frame_step_mode) {
        // entering 5-step mode clocks everything immediately
        frame_tick(time, true);
    }
}

static void dmc_restart_sample()
{
    apu.dmc_current_addr = apu.dmc_sample_addr;
    apu.dmc_bytes_remaining = apu.dmc_sample_length;
}

MITE_ALWAYS_INLINE static void dmc_apply_disable()
{
    apu.pending &= ~APU_PENDING_DMC_DISABLE;
    apu.dmc_bytes_remaining = 0;
    dma_stop_dmc_transfer(); // aborts a DMA that hasn't started yet
}

static void dmc_start_transfer()
{
    if (apu.dmc_buffer_empty && apu.dmc_bytes_remaining != 0) {
        dma_start_dmc_transfer();
    }
}

// Runs the output bits up to and including time.
static void dmc_advance(u32 time)
{
    while ((s32)(time - apu.dmc_bit_time) >= 0) {
        if (!apu.dmc_silence) {
            if (apu.dmc_shift_register & 0x01) {
                if (apu.dmc_level <= 125) {
                    apu.dmc_level += 2;
                }
            } else if (apu.dmc_level >= 2) {
                apu.dmc_level -= 2;
            }
            record_dmc(apu.dmc_bit_time);
            apu.dmc_shift_register >>= 1;
        }
        if (--apu.dmc_bits_remaining == 0) {
            apu.dmc_bits_remaining = 8;
            apu.dmc_silence = apu.dmc_buffer_empty;
            if (!apu.dmc_buffer_empty) {
                apu.dmc_shift_register = apu.dmc_read_buffer;
                apu.dmc_buffer_empty = true;
                // right after a $4015 enable, the DMA waits for the start delay instead
                if (!(apu.pending & APU_PENDING_DMC_START)) {
                    dmc_start_transfer();
                }
            }
        }
        dmc_last_bit_time = apu.dmc_bit_time;
        apu.dmc_bit_time += apu.dmc_period;
    }
}

static u8 read_status(bool peek)
{
    u8 status = 0;
    for (u8 i = 0; i < 4; i++) {
        if (apu.length_counters[i].counter != 0) {
            status |= 1 << i;
        }
    }
    if (apu.dmc_bytes_remaining != 0) {
        status |= 0x10;
    }
    if (apu.frame_irq_flag) {
        // a read clears the flag at the start of the next APU cycle (seen by later reads)
        u32 time = emu_device_time();
        if (!(apu.pending & APU_PENDING_FRAME_IRQ_CLEAR)) {
            if (!peek) {
                apu.pending |= APU_PENDING_FRAME_IRQ_CLEAR;
                apu.frame_irq_read_time = time;
            }
            status |= 0x40;
        } else if (time - apu.frame_irq_read_time < 1u + (apu.frame_irq_read_time & 0x01)) {
            status |= 0x40;
        } else if (!peek) {
            apu.pending &= ~APU_PENDING_FRAME_IRQ_CLEAR;
            apu.frame_irq_flag = false;
        }
    }
    if (emu.irq_sources & IRQ_SOURCE_DMC) {
        status |= 0x80;
    }
    return status;
}

MITE_COLD static void reset(bool soft_reset, u32 time)
{
    apu.frame_step_time = time + FRAME_STEP_CYCLES[0][0];
    apu.frame_write_time = time + 3; // reset acts as a $4017 write that keeps the mode
    apu.frame_tick_time = time - 2;
    apu.frame_irq_read_time = 0;
    apu.dmc_bit_time = time + DMC_PERIODS[0]; // the power-on period, without a bit on the first cycle
    apu.dmc_start_time = 0;
    apu.dmc_disable_time = 0;
    apu.square_periods[0] = 0;
    apu.square_periods[1] = 0;
    apu.triangle_period = 0;
    apu.dmc_period = DMC_PERIODS[0];
    if (!soft_reset) {
        apu.dmc_sample_addr = 0xC000;
        apu.dmc_sample_length = 1;
    }
    apu.dmc_current_addr = 0;
    apu.dmc_bytes_remaining = 0;
    for (LengthCounter& lc : apu.length_counters) {
        // the triangle's length counter survives a soft reset
        if (!soft_reset || &lc != &apu.length_counters[2]) {
            lc.counter = 0;
            lc.reload_value = 0;
            lc.previous_counter = 0;
            lc.halt = false;
            lc.new_halt = false;
        }
        lc.enabled = false;
    }
    for (Envelope& envelope : apu.envelopes) {
        envelope.ctrl = 0;
        envelope.divider = 0;
        envelope.decay_level = 0;
        envelope.start = false;
    }
    for (Sweep& sweep : apu.sweeps) {
        sweep.ctrl = 0;
        sweep.divider = 0;
        sweep.reload = false;
    }
    apu.triangle_ctrl = 0;
    apu.triangle_linear_counter = 0;
    apu.triangle_linear_reload = false;
    apu.noise_ctrl = 0;
    apu.pending = APU_PENDING_FRAME_WRITE;
    apu.frame_step = 0;
    if (!soft_reset) {
        apu.frame_step_mode = 0;
    }
    apu.frame_write_value = apu.frame_step_mode << 7;
    apu.frame_inhibit_irq = false;
    apu.frame_irq_flag = false;
    apu.dmc_read_buffer = 0;
    apu.dmc_shift_register = 0;
    apu.dmc_bits_remaining = 8;
    apu.dmc_level = 0;
    apu.dmc_buffer_empty = true;
    apu.dmc_silence = true;
    apu.dmc_irq_enabled = false;
    apu.dmc_loop = false;
}

//
// public interface
//

MITE_COLD void apu_hard_reset()
{
    // the power-up CPU reset sequence doesn't run as real cycles, so start the APU 8 cycles earlier
    u32 time = emu.cpu_time - 8;
    expansion_audio = mapper->has_expansion_audio();
    reset(false, time);
    resync(time);
    apply_frame_write(apu.frame_write_time);
    update_deadline();
}

MITE_COLD void apu_soft_reset()
{
    emu_remove_irq_source(IRQ_SOURCE_APU_FRAME_COUNTER);
    emu_remove_irq_source(IRQ_SOURCE_DMC);
    u32 time = emu_device_time();
    catch_up_channels(time);
    if (expansion_audio) {
        mapper->catch_up_audio(time);
    }
    reset(true, time);
    // the triangle restarts its sequence (output 15) and the DMC's level is cleared, which would thump
    resync(time);
    update_deadline();
}

MITE_NEVER_INLINE void apu_handle_deadline()
{
    u32 time = emu.cpu_time;
    auto due = [time](u32 t) {
        return (s32)(time - t) >= 0;
    };

    // in this order: DMC delays (seeing the previous cycle), frame counter, length counter writes,
    // DMC output
    dmc_advance(time - 1);
    if ((apu.pending & APU_PENDING_DMC_DISABLE) && due(apu.dmc_disable_time)) {
        dmc_apply_disable();
    }
    if ((apu.pending & APU_PENDING_DMC_START) && due(apu.dmc_start_time)) {
        apu.pending &= ~APU_PENDING_DMC_START;
        dmc_start_transfer();
    }

    bool frame_step_due = due(apu.frame_step_time);
    bool frame_write_due = (apu.pending & APU_PENDING_FRAME_WRITE) && due(apu.frame_write_time);
    if (frame_step_due || frame_write_due) {
        // Timer steps at time see the clocked settings. Mixing on every frame step and write keeps
        // the deltas within a quarter frame.
        catch_up_channels(time - 1);
        mix_samples(time - 1);
    }
    if (frame_step_due) {
        u8 step = apu.frame_step;
        const u16* step_cycles = FRAME_STEP_CYCLES[apu.frame_step_mode];
        if (apu.frame_step_mode == 0 && step >= 3) {
            // the IRQ flag is set on the last 3 cycles of the 4-step sequence
            apu.frame_irq_flag = true;
            apu.pending &= ~APU_PENDING_FRAME_IRQ_CLEAR;
            if (!apu.frame_inhibit_irq) {
                emu_add_irq_source(IRQ_SOURCE_APU_FRAME_COUNTER);
            } else if (step == 5) {
                apu.frame_irq_flag = false;
            }
        }
        if (FRAME_STEP_TICK[step]) {
            frame_tick(time, FRAME_STEP_TICK[step] == 2);
        }
        if (step == 5) {
            apu.frame_step = 0;
            apu.frame_step_time += step_cycles[0];
        } else {
            apu.frame_step = step + 1;
            apu.frame_step_time += step_cycles[step + 1] - step_cycles[step];
        }
    }
    if (frame_write_due) {
        apply_frame_write(time);
    }

    if (apu.pending & APU_PENDING_LENGTH_WRITE) {
        apu.pending &= ~APU_PENDING_LENGTH_WRITE;
        catch_up_channels(time - 1); // like the frame clocks
        for (LengthCounter& lc : apu.length_counters) {
            apply_length_counter_write(lc);
        }
        record_channels(time);
    }
    dmc_advance(time);
    apu_deadline = earliest_deadline();
}

void apu_pause(u32 cycles)
{
    apu.frame_step_time += cycles;
    apu.frame_write_time += cycles;
    apu.frame_tick_time += cycles;
    apu.frame_irq_read_time += cycles;
    apu.dmc_bit_time += cycles;
    apu.dmc_start_time += cycles;
    apu.dmc_disable_time += cycles;
    synth.base_time += cycles;
    for (SynthChannel& ch : synth.channels) {
        ch.edge_time += cycles;
    }
    update_deadline();
}

u8 apu_mem_peek(u16 addr)
{
    MITE_ASSERT(addr == 0x4015);

    return read_status(true);
}

u8 apu_mem_read(u16 addr)
{
    MITE_ASSERT(addr == 0x4015);

    u8 status = read_status(false);
    emu_remove_irq_source(IRQ_SOURCE_APU_FRAME_COUNTER);
    return status;
}

void apu_mem_write(u16 addr, u8 val)
{
    MITE_ASSERT(0x4000 <= addr && addr <= 0x4017 && addr != 0x4014 && addr != 0x4016);

    u32 time = emu_device_time();
    if (addr < 0x4010) {
        u8 channel = (addr >> 2) & 0x03;
        LengthCounter& lc = apu.length_counters[channel];
        Envelope& envelope = apu.envelopes[channel == 3 ? 2 : channel]; // not the triangle's
        auto load_length = [&] {
            if (lc.enabled) {
                lc.reload_value = LENGTH_TABLE[val >> 3];
                lc.previous_counter = lc.counter;
            }
        };
        catch_up_channel(channel, time);
        switch (addr) {
        case 0x4000:
        case 0x4004:
        case 0x400C:
            envelope.ctrl = val;
            lc.new_halt = val & 0x20;
            break;
        case 0x4001:
        case 0x4005:
            apu.sweeps[channel].ctrl = val;
            apu.sweeps[channel].reload = true;
            break;
        case 0x4002:
        case 0x4006:
            apu.square_periods[channel] = (apu.square_periods[channel] & 0x0700) | val;
            break;
        case 0x4003:
        case 0x4007:
            apu.square_periods[channel] = (apu.square_periods[channel] & 0x00FF) | ((val & 0x07) << 8);
            synth.channels[channel].position = 0;
            envelope.start = true;
            load_length();
            break;
        case 0x4008:
            apu.triangle_ctrl = val;
            lc.new_halt = val & 0x80;
            break;
        case 0x400A:
            apu.triangle_period = (apu.triangle_period & 0x0700) | val;
            break;
        case 0x400B:
            apu.triangle_period = (apu.triangle_period & 0x00FF) | ((val & 0x07) << 8);
            apu.triangle_linear_reload = true;
            load_length();
            break;
        case 0x400E:
            apu.noise_ctrl = val;
            break;
        case 0x400F:
            envelope.start = true;
            load_length();
            break;
        default: // $4009, $400D
            break;
        }
        // takes effect after a frame clock on the next cycle, if there is one
        if (apu_deadline != time + 1) {
            apply_length_counter_write(lc);
        } else {
            apu.pending |= APU_PENDING_LENGTH_WRITE;
        }
        record_channel(channel, time);
        return;
    }

    switch (addr) {
    case 0x4010:
        dmc_advance(time);
        apu.dmc_irq_enabled = val & 0x80;
        apu.dmc_loop = val & 0x40;
        apu.dmc_period = DMC_PERIODS[val & 0x0F];
        if (dmc_last_bit_time == time) {
            // the bit ran before the write, but on a console the timer reloads after it
            apu.dmc_bit_time = time + apu.dmc_period;
        }
        if (!apu.dmc_irq_enabled) {
            emu_remove_irq_source(IRQ_SOURCE_DMC);
        }
        break;
    case 0x4011:
        dmc_advance(time);
        pcm_writes++;
        apu.dmc_level = val & 0x7F;
        record_dmc(time);
        break;
    case 0x4012:
        apu.dmc_sample_addr = 0xC000 | (val << 6);
        break;
    case 0x4013:
        apu.dmc_sample_length = (val << 4) | 0x0001;
        break;
    case 0x4015:
        dmc_advance(time);
        emu_remove_irq_source(IRQ_SOURCE_DMC);
        catch_up_channels(time);
        for (u8 i = 0; i < 4; i++) {
            LengthCounter& lc = apu.length_counters[i];
            lc.enabled = (val >> i) & 0x01;
            if (!lc.enabled) {
                lc.counter = 0;
            }
        }
        record_channels(time);
        if (!(val & 0x10)) {
            // takes effect after a delay; a DMA starting meanwhile is aborted (but halts the CPU)
            if (!(apu.pending & APU_PENDING_DMC_DISABLE)) {
                apu.pending |= APU_PENDING_DMC_DISABLE;
                apu.dmc_disable_time = time + 2 + (time & 0x01);
            }
        } else {
            if ((apu.pending & APU_PENDING_DMC_DISABLE) && emu_devices_frozen()) {
                // Overclocking: the CPU wrote the disable long before, though both take effect now.
                // Sound drivers restart a sample with the two writes.
                dmc_apply_disable();
            }
            if (apu.dmc_bytes_remaining == 0) {
                dmc_restart_sample();
                apu.pending |= APU_PENDING_DMC_START;
                apu.dmc_start_time = time + 2 + (time & 0x01);
            }
        }
        break;
    case 0x4017:
        apu.pending |= APU_PENDING_FRAME_WRITE;
        apu.frame_write_time = time + 3 + (time & 0x01);
        apu.frame_write_value = val;
        apu.frame_inhibit_irq = val & 0x40;
        if (apu.frame_inhibit_irq) {
            emu_remove_irq_source(IRQ_SOURCE_APU_FRAME_COUNTER);
            apu.pending &= ~APU_PENDING_FRAME_IRQ_CLEAR;
            apu.frame_irq_flag = false;
        }
        break;
    default:
        MITE_DEFAULT_UNREACHABLE;
    }
    update_deadline();
}

u16 apu_dmc_read_address()
{
    return apu.dmc_current_addr;
}

MITE_NEVER_INLINE void apu_dmc_set_read_buffer(u8 value)
{
    // DMA cycles access memory before the APU runs its cycle
    u32 time = emu_device_time() - 1;
    dmc_advance(time);

    if (apu.dmc_bytes_remaining != 0) {
        apu.dmc_read_buffer = value;
        apu.dmc_buffer_empty = false;
        if (++apu.dmc_current_addr == 0) {
            apu.dmc_current_addr = 0x8000;
        }
        if (--apu.dmc_bytes_remaining == 0) {
            if (apu.dmc_loop) {
                dmc_restart_sample();
            } else if (apu.dmc_irq_enabled) {
                emu_add_irq_source(IRQ_SOURCE_DMC);
            }
        }
    }

    // A one-byte sample whose DMA ends right before the bit counter reloads restarts, and its next
    // DMA is requested and aborted (halting the CPU for a cycle).
    if (apu.dmc_sample_length == 1 && !apu.dmc_loop && apu.dmc_bits_remaining == 1 && apu.dmc_bit_time - time <= 2) {
        apu.dmc_shift_register = apu.dmc_read_buffer;
        apu.dmc_buffer_empty = false;
        dmc_restart_sample();
        apu.pending |= APU_PENDING_DMC_DISABLE;
        apu.dmc_disable_time = time + 3;
    }

    update_deadline();
}

//
// mapper interface
//

void apu_add_expansion_delta(u32 time, s32 delta)
{
    // as add_delta()
    u32 position = sample_position(time);
    u32 index = min(position >> POSITION_FRACTION_BITS, DELTA_COUNT);
    s32 late = (index < DELTA_COUNT) ? delta * (s32)((position >> (POSITION_FRACTION_BITS - 16)) & 0xFFFF) : 0;
    expansion_deltas[index] += delta * 65536 - late;
    expansion_deltas[index + 1] += late;
}

Span<s32> apu_expansion_samples(u32 time)
{
    u32 count = min(sample_position(time) >> POSITION_FRACTION_BITS, DELTA_COUNT);
    u32 first = min((u32)synth.expansion_samples, count);
    synth.expansion_samples = (u16)count;
    return {expansion_deltas + first, count - first};
}

u32 apu_cycles_per_sample()
{
    return synth.cycles_per_sample;
}

//
// audio output
//

void apu_set_audio_rate(u32 cycles_per_sample_q16)
{
    MITE_ASSERT(cycles_per_sample_q16 >= 17 << 16); // fits DELTA_COUNT
    MITE_ASSERT(cycles_per_sample_q16 < 256 << 16); // fits the fast noise's edge count

    synth.next_samples_per_cycle = (u32)((1ull << (16 + POSITION_FRACTION_BITS)) / cycles_per_sample_q16);
    synth.next_cycles_per_sample = cycles_per_sample_q16;
}

static Span<const s16> drain_mixed_samples()
{
    u32 count = synth.sample_count;
    synth.sample_count = 0;
    return {audio_samples, count};
}

Span<const s16> apu_mixed_audio_samples()
{
    // the cart's sound too, which spreads its cost over frequent drains
    if (expansion_audio) [[unlikely]] {
        mapper->catch_up_audio(emu_device_time() - 1);
    }
    return drain_mixed_samples();
}

Span<const s16> apu_audio_samples()
{
    // may run in ppu_tick(), before this cycle's deadline handler or DMA access
    u32 time = emu_device_time() - 1;
    catch_up_channels(time);
    dmc_advance(time);
    mix_samples(time);
    synth.samples_per_cycle = synth.next_samples_per_cycle;
    synth.cycles_per_sample = synth.next_cycles_per_sample;
    return drain_mixed_samples();
}

//
// serialization
//

template <typename Serializer>
MITE_COLD void apu_serialize(Serializer& s)
{
    constexpr bool LOADING = std::is_same_v<Serializer, Deserializer>;

    if constexpr (!LOADING) {
        dmc_advance(emu.cpu_time); // canonical saves
    }

    s(apu);

    if constexpr (LOADING) {
        apu_deadline = earliest_deadline();
        resync(emu.cpu_time - 1); // the DMC is at cpu_time
    }
}

template void apu_serialize<Serializer>(Serializer& s);
template void apu_serialize<Deserializer>(Deserializer& s);

} // namespace mite
