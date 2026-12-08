#pragma once

#include <base/data_buffer.hpp>
#include <base/result.hpp>
#include <base/span.hpp>
#include <base/stream.hpp>
#include <emu/common.hpp>
#include <cstdint>

namespace mite {

// Inserts the cart. The frontend then restores emu_battery_ram() and turns the console on with
// emu_hard_reset().
Result<void> emu_initialize();

void emu_deinitialize();

// As if the console was turned off and on: the cart's battery RAM is kept.
void emu_hard_reset();

// The reset button: the cart doesn't see it.
void emu_soft_reset();

// What the cart's battery keeps (empty without one), for the frontends to keep in a file: blank after
// emu_initialize(), kept by both resets, and in save states.
Span<byte> emu_battery_ram();

// Puts emu_battery_ram() in its state on a cart never played, before a save is loaded over it.
void emu_blank_battery_ram();

// Famicom Disk System: the disk's sides (0 for a cart), and the side in the drive or going in
u8 emu_disk_side_count();
u8 emu_disk_side();

// Ejects the disk, and inserts a side about a second later: games wait to see the drive empty.
void emu_insert_disk(u8 side);

// Runs until shortly after frontend_end_frame(), still between frames.
void emu_run_frame();

u32 emu_frame_count();

// Whether the light gun is plugged into controller port 2 instead of a controller (default: no)
void emu_set_light_gun_connected(bool connected);
// The scanline the PPU is on (0-261), for a light gun that looks at the frame drawn so far
u16 emu_scanline();

// Whether odd frames skip a dot: rendering was on where the PPU skips it, at the end of the last
// pre-render line. A composite signal's color pattern then repeats every 2 frames, else every 3
// (Battletoads blanks there). Up to date from a frame's first scanline.
bool emu_odd_frames_skip_dot();

// Overclocking: extra lines where only the CPU runs (the APU and the mapper's timers stand still),
// e.g. 132 for 50% more CPU time per frame (multiples of 6 keep the APU's timing exact). Post-render
// lines come after the picture, before the vblank NMI; vblank lines after it: some games break with
// one kind but not the other. Both can be combined, and take effect where they start next. The
// defaults are 0. Post-render lines add to the ones Dendy games always get.
void emu_set_extra_postrender_lines(u16 count);
void emu_set_extra_vblank_lines(u16 count);
// Those a frame gets at most, for a frontend to leave time for
u32 emu_extra_lines();

// Without the sprite limit, up to 32 sprites are drawn per scanline instead of 8, against flicker,
// except where a game stacks 8 at one position to hide the others (an adaptive limit).
// Games see no difference. Takes effect from the next scanline. The default is true.
void emu_set_limit_sprites(bool limit);

// Mono, NTSC CPU cycles per sample (Q16), at least 17 (about 105 kHz). Takes effect at the next
// emu_audio_samples(). The default is 48 kHz.
void emu_set_audio_rate(u32 cycles_per_sample_q16);

// Drains the samples rendered so far; valid until the next call. Call at least every 2048 samples
// (e.g. in frontend_end_frame()).
Span<const s16> emu_audio_samples();

// Drains only the samples already mixed, which the emulator does at least every quarter frame (up to
// 200 samples at 48 kHz): much cheaper than emu_audio_samples(), which renders up to now. Also
// synthesizes the cart's sound, so that frequent calls spread its cost.
Span<const s16> emu_mixed_audio_samples();

// Save states are streamed and compressed, so that they needn't fit in memory at once. Only
// possible between frames: after frontend_end_frame(), before the pre-render scanline.
Result<void> emu_save_state(Writer& writer);
Result<void> emu_save_state(DataBuffer& buffer);

// An invalid state is rejected before anything changes, except that a streamed one's payload is only
// checked once loaded: if it's corrupt, the console is reset. The error says why, for the player:
// BAD_SAVE_FILE (the log has more), or "OLD SAVE (V0.9.0)" or "NEWER SAVE (V1.1.0)" for a state of
// another version.
inline constexpr const char* BAD_SAVE_FILE = "BAD SAVE FILE";
Result<void> emu_load_state(Reader& reader);
Result<void> emu_load_state(Span<const byte> data);

} // namespace mite
