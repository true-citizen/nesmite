#include <platform/mcu/audio/audio_queue.hpp>
#include <base/min_max.hpp>
#include <platform/mcu/video/output.hpp>

namespace mite {

MITE_HOT_BSS_ALONE AudioQueue audio_queue;

void audio_queue_push(Span<const s16> samples)
{
    auto& q = audio_queue;
    u32 written = q.written.load(std::memory_order_relaxed);
    u32 space = AUDIO_QUEUE_SIZE - (written - q.read.load(std::memory_order_acquire));
    u32 count = min((u32)samples.size(), space);
    u32 start = written % AUDIO_QUEUE_SIZE;
    u32 first = min(count, AUDIO_QUEUE_SIZE - start); // up to the wrap
    // a loop, not memcpy: the variable-length copies would call into the bootrom on the M0+
    const s16* src = samples.begin();
    s16* dst = q.samples + start;
    for (u32 i = 0; i < first; i++) {
        *dst++ = *src++;
    }
    dst = q.samples;
    for (u32 i = first; i < count; i++) {
        *dst++ = *src++;
    }
    q.written.store(written + count, std::memory_order_release);
}

MITE_COLD void audio_queue_fade_out()
{
    static constexpr u32 FADE = 256;
    auto& q = audio_queue;
    u32 read = q.read.load(std::memory_order_acquire);
    // Without room for the whole fade, it replaces the last samples queued, which the output is then
    // over half the queue away from.
    u32 start = read + min(q.written.load(std::memory_order_relaxed) - read, AUDIO_QUEUE_SIZE - FADE);
    s32 last = q.samples[(start - 1) % AUDIO_QUEUE_SIZE];
    for (u32 i = 0; i < FADE; i++) {
        q.samples[(start + i) % AUDIO_QUEUE_SIZE] = (s16)(last * (s32)(FADE - 1 - i) / (s32)FADE);
    }
    // then silence up to the target, which a dry output needs to play it
    u32 end = start + FADE;
    s32 missing = min(audio_target(), (s32)AUDIO_QUEUE_SIZE) - (s32)(end - read);
    for (; missing > 0; missing--) {
        q.samples[end++ % AUDIO_QUEUE_SIZE] = 0;
    }
    q.written.store(end, std::memory_order_release);
}

u32 audio_queue_level()
{
    auto& q = audio_queue;
    return q.written.load(std::memory_order_relaxed) - q.read.load(std::memory_order_relaxed);
}

u32 audio_queue_rate()
{
    // a NES frame (29780.5 CPU cycles) per output frame, which may be a little longer or shorter
    static_assert(OUTPUT_AUDIO_RATE == (u32)((59561ull << 16) / (2 * SAMPLES_PER_FRAME)));
    s32 rate = (s32)((u64)OUTPUT_AUDIO_RATE * output_timing().frame_cycles / output_frame_cycles());
    s32 distance = clamp<s32>((s32)audio_queue_level() - audio_target(), -AUDIO_RANGE, AUDIO_RANGE);
    return (u32)(rate + rate / 400 * distance / AUDIO_RANGE);
}

} // namespace mite
