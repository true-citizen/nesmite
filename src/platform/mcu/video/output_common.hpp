#pragma once

#include <platform/mcu/audio/audio_queue.hpp>
#include <platform/mcu/video/output.hpp>
#include <ui/overlay.hpp>
#include <atomic>

namespace mite {

// What the video outputs share: the screen between the cores (output.cpp), and what core 1 makes of
// it (output_line.inc).

inline constexpr u32 NES_WIDTH = 256;
inline constexpr u32 NES_HEIGHT = 240;
inline constexpr u32 GROUPS_WIDE = (NES_WIDTH + 6) / 7;
// A line's colors in lane_colors: its 32, then those of the overlay, for the levels of its
// glyphs, and black
inline constexpr u32 SLOT_SHADOW = 32; // also for the spare level
inline constexpr u32 SLOT_TEXT = 33; // by ramp, at the line's row of the glyphs
inline constexpr u32 SLOT_BLACK = SLOT_TEXT + OVERLAY_RAMPS; // past the scaled picture, and where cropped
inline constexpr u32 LINE_COLORS = SLOT_BLACK + 1;
// 4 unpacked pixels in black (see Output)
inline constexpr u32 BLACK_PIXELS = SLOT_BLACK * 4 * 0x01010101;

// Sets of scanline colors per frame written (see Screen)
inline constexpr u32 FRAME_COLORS = 32;

// The picture, which core 0 writes and core 1 shows, with scanlines identified as (frame << 8) | y,
// wrapping cleanly. Frames written alternate between the halves of colors, as the screen holds parts of
// two frames: a half is free once the next frame has written all its lines.
struct Screen final
{
    Scanline lines[NES_HEIGHT];
    ScanlineColors colors[2 * FRAME_COLORS];
    u8 line_colors[NES_HEIGHT]; // index of each line's set in colors
    std::atomic<u32> next; // the scanline core 1 takes next
    std::atomic<u32> palette_version; // of nes_palette
    std::atomic<ScalingMode> scaling;
    std::atomic<CropMode> crop;
    std::atomic<ScanlineMode> scanlines;
    std::atomic<bool> odd_frames_skip_dot;
};

// What the output's color tables hold
struct LineColorsKey final
{
    ScanlineColors colors;
    u32 tone; // the brightness of the colors, | the palette's version << 8
    u32 shade; // of the text colors (ramp_shade())
};

// The overlay, the palette, the scaling and the crop as core 0 left them in the vertical blank,
// taken for a frame
struct FrameOverlay final
{
    bool shown;
    ScalingMode scaling;
    CropMode crop;
    u32 palette; // version
    u32 row; // of cells last scanned
    u32 first; // its columns with glyphs, [first, end)
    u32 end;
};

// The overlay's cells over a line: the columns [first, end) of a row, at row glyph_y of their glyphs
struct LineCells final
{
    const OverlayCell* row;
    u32 first;
    u32 end;
    u32 glyph_y;
};

// On the RP2040, in a bank of their own (see ld/sdk_overrides/rp2040/)
#define MITE_OUTPUT_BSS __attribute__((section(".bss.output")))

extern Screen screen;

// Clears the screen, for output_start().
void output_init_screen();

// output_line_count() at row 0 of its frame
u32 output_frame_line_count();

} // namespace mite
