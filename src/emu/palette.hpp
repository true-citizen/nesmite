#pragma once

#include <emu/common.hpp>
#include <array>
#include <cstdint>

namespace mite {

enum NesPaletteId : u8
{
    PALETTE_FBX_SMOOTH,
    PALETTE_FBX_NES_CLASSIC,
    PALETTE_FBX_COMPOSITE_DIRECT,
    PALETTE_FBX_PVM_STYLE_D93,
    PALETTE_MESEN,
    PALETTE_SONY_CXA,
    PALETTE_NES_SIGNAL, // composite builds only: the PPU's own signal, Composite Direct as RGB
    NES_PALETTES,
};

// The colors on a line: the 64 NES colors, then the UI colors (for Home), up to 254 (0xFF is none)
inline constexpr u32 NES_COLORS = 64;

// The colors of the palette in use, as RGB: the NES's 64 (FBX Smooth until another is selected),
// copied from the palettes kept with the cold code
extern std::array<u32, NES_COLORS> nes_palette;
extern NesPaletteId selected_nes_palette;
// The UI's colors, from NES_COLORS, as RGB (select_home_palette())
extern const u32* ui_palette;

void select_nes_palette(NesPaletteId id);

// A channel darkened by emphasis: c * 214 / 255, without a division
MITE_ALWAYS_INLINE constexpr u32 deemphasize(u32 c)
{
    return (c * 6875) >> 13;
}

// A color as ARGB: an NES color with the emphasis bits (PPUMASK bits 5-7: red, green, blue), or a UI color
MITE_ALWAYS_INLINE u32 nes_color(u32 emphasis, u32 color)
{
    if (color >= NES_COLORS) {
        return 0xFF000000 | ui_palette[color - NES_COLORS];
    }
    u32 rgb = nes_palette[color];
    // Each emphasis bit darkens the other channels, except in columns $xE and $xF.
    if (emphasis != 0 && (color & 0x0E) != 0x0E) {
        u32 r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
        if (emphasis & 1) {
            g = deemphasize(g);
            b = deemphasize(b);
        }
        if (emphasis & 2) {
            r = deemphasize(r);
            b = deemphasize(b);
        }
        if (emphasis & 4) {
            r = deemphasize(r);
            g = deemphasize(g);
        }
        rgb = (r << 16) | (g << 8) | b;
    }
    return 0xFF000000 | rgb;
}

// Whether the light gun sees a color as light: the two lightest rows of the NES's palette, but
// their grays and blacks ($xD-$xF), and none of the UI's
MITE_ALWAYS_INLINE constexpr bool light_gun_sees(u32 color)
{
    return color < NES_COLORS && color >= 0x20 && (color & 0x0F) <= 0x0C;
}

} // namespace mite
