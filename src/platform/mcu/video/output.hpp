#pragma once

#include <base/common.hpp>
#include <emu/frontend_emu.hpp>
#include <ui/settings.hpp>

namespace mite {

// Video output on core 1: HDMI at 640x480 and 60 Hz (or 1280x720), with the NES picture doubled
// (tripled at 720p) or scaled, and centered; composite video; or an LCD. Scanlines reach core 1
// through a single frame buffer, which paces the emulator to the output and keeps showing the last
// frame. Core 1 also sends the audio (audio/audio_queue.hpp).

// The output's lines: system clock cycles in each, in a frame, and those each NES line of the picture
// shows on
struct OutputTiming final
{
    u32 line_cycles;
    u32 frame_lines;
    u32 rows_per_line;
    u32 frame_cycles; // on average

    constexpr u32 picture_lines() const
    {
        return rows_per_line * 240;
    }

    constexpr bool operator==(const OutputTiming&) const = default;
};

#if MITE_FEATURE_COMPOSITE_VIDEO
// 88 cycles per subcarrier cycle, a NES line per output line, frames averaging a dot short
inline constexpr u32 OUTPUT_CLOCK_KHZ = 315000;
inline constexpr OutputTiming COMPOSITE_TIMING = {20005, 262, 1, 5241368};
#elif MITE_FEATURE_LCD_VIDEO
// One output line per NES line, with NES timing. The SPI, at a quarter of the system clock, sends a
// row of the picture in each.
inline constexpr u32 OUTPUT_CLOCK_KHZ = 252000;
inline constexpr OutputTiming LCD_TIMING = {16004, 262, 1, 16004 * 262};
#else
// 10 cycles per pixel from the PIO, and from the HSTX, which has a clock of its own, the same at
// either resolution
inline constexpr u32 OUTPUT_CLOCK_KHZ = MITE_FEATURE_HDMI_720P ? 288000 : 252000;

// An HDMI mode's timing from its pixel clock and totals, rounded to whole cycles
constexpr OutputTiming hdmi_timing(u32 pixel_khz, u32 h_total, u32 v_total, u32 rows_per_line)
{
    auto cycles = [&](u64 pixels) {
        return (u32)((pixels * OUTPUT_CLOCK_KHZ + pixel_khz / 2) / pixel_khz);
    };
    return {cycles(h_total), v_total, rows_per_line, cycles((u64)h_total * v_total)};
}

// By resolution, those the build sends (checked against the modes in hdmi_signal.inc)
inline constexpr OutputTiming HDMI_TIMINGS[] = {
    hdmi_timing(25200, 800, 525, 2),
#if MITE_FEATURE_HDMI_720P
    hdmi_timing(74400, 1650, 750, 3),
#endif
};
#endif

#if MITE_FEATURE_HDMI_720P
// Set before output_start(), then by output_set_resolution()
extern Resolution output_resolution;
inline const OutputTiming& output_timing()
{
    return HDMI_TIMINGS[output_resolution];
}
#elif MITE_FEATURE_COMPOSITE_VIDEO
constexpr const OutputTiming& output_timing()
{
    return COMPOSITE_TIMING;
}
#elif MITE_FEATURE_LCD_VIDEO
constexpr const OutputTiming& output_timing()
{
    return LCD_TIMING;
}
#else
constexpr const OutputTiming& output_timing()
{
    return HDMI_TIMINGS[RESOLUTION_480P];
}
#endif

#if MITE_FEATURE_LCD_VIDEO
// The average frame length in cycles: LCD frames run a little long or short to follow the panel
u32 output_frame_cycles();
#else
inline u32 output_frame_cycles()
{
    return output_timing().frame_cycles;
}
#endif

void output_start();

#if MITE_FEATURE_LCD_VIDEO
// Whether the output follows the panel redraw, which needs the panel to report its line. Waits for
// the output to start.
bool output_tear_free();
#else
constexpr bool output_tear_free()
{
    return true;
}
#endif

#if MITE_FEATURE_HDMI_720P
// Restarts the output at another resolution, between frames: the picture carries on, the queued sound
// is dropped.
void output_set_resolution(Resolution resolution);
#endif

// How far the emulator may write ahead of the output at normal speed, in NES lines
inline constexpr u32 OUTPUT_NEAR_LEAD = 8;

// How far the emulator may write ahead of the output
enum OutputPacing : u8
{
    OUTPUT_PACING_NEAR, // a few lines, for the least latency, plus time for the extra lines
    // over two output frames, each line between their showing it: shown in both, and drawn evenly
    OUTPUT_PACING_HALF,
    // a frame, each line once the output has shown it: drawn faster than shown, without tearing
    OUTPUT_PACING_AHEAD,
};

// The buffer's scanline y, which the output shows as it is, once the emulator is far enough along.
// Each frame begun must write all scanlines.
Scanline& output_begin_scanline(u8 y, OutputPacing pacing);

// The emulator's extra lines per frame, which OUTPUT_PACING_NEAR leaves time for: it writes the first
// scanline as late as ever, and the others further ahead. Also delays the audio to match, at half
// speed too. 0 when fast-forwarding, which keeps the audio's level differently.
void output_set_extra_lines(u32 lines);

// Waits until the output is within lead NES lines of the emulator's line y (0-261), so that what the
// emulator does there, such as reading the controllers, isn't early: the scanlines alone don't pace it
// between two frames' pictures.
void output_wait_near_line(u16 y, u32 lead);

// The colors of the scanline begun last and of the ones after it.
void output_set_colors(const ScanlineColors& colors);

// Whether odd frames skip a dot (Frontend::odd_frames_skip_dot()), for the composite color pattern:
// set before a frame's first scanline, for the next output frame (later ones too, until set again).
void output_set_odd_frames_skip_dot(bool skip);

// Whether a frame begun now would be shown next, not after the last frame written.
bool output_next_frame_free();

// Output lines started so far, wrapping
u32 output_line_count();

// The output's row at lines, an output_line_count() just read
u32 output_row_at(u32 lines);

// NES lines shown partly or wholly from the frame before since the output started, as core 1 encoded
// them too late (expected never)
u32 output_late_lines();

// Lines the output took before the emulator finished them (should stay 0)
u32 output_unfinished_lines();

// The output shows the overlay (ui/overlay.hpp) over the picture, as of each frame's start. Waits for
// the start of the next vertical blank, from which the overlay and the palette may change without
// tearing for about 40 lines.
void output_wait_for_blank();

// Waits while the output takes NES lines [first, end), whose overlay cells may then change without
// tearing (the other rows' too, if they stay empty).
void output_wait_outside_lines(u32 first, u32 end);

// After select_nes_palette() (in the vertical blank)
void output_palette_changed();

// How the picture fills the width, which of its borders show black (crop_overscan), and its
// scanlines (any mode black on the RP2040), from the next frame the output starts
void output_set_picture(ScalingMode scaling, CropMode crop, ScanlineMode scanlines);

} // namespace mite
