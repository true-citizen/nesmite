#include <ui/home.hpp>
#include <base/version.hpp>
#include <emu/palette.hpp>
#include <ui/menu_common.hpp>
#include <ui/overlay.hpp>
#include <array>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string_view>
#include <utility>

namespace mite {

static constexpr u32 WIDTH = 256;
static constexpr u32 HEIGHT = 240;
// The safe area's 8 pixels, plus 4 more on the sides and top; the bottom keeps 8, as the glyphs
// leave about 10 there
static constexpr u32 PADDING = 12, BOTTOM_PADDING = 8;
static constexpr u32 CONTENT_RIGHT = WIDTH - PADDING, CONTENT_BOTTOM = HEIGHT - BOTTOM_PADDING;
static constexpr u32 TABS_TOP = PADDING, TABS_HEIGHT = 15;
// the separator sits a pixel below the middle of the gap between the tabs and the content
static constexpr u32 SEPARATOR_TOP = TABS_TOP + TABS_HEIGHT + 5, SEPARATOR_HEIGHT = 2;
static constexpr u32 CONTENT_TOP = SEPARATOR_TOP + SEPARATOR_HEIGHT + 6;
// 17 rows, a separator, and the row of hints, which ends at the bottom's inset
static constexpr u32 LIST_ROWS = 17;
static constexpr u32 LABEL_X = PADDING + 2; // of the settings' labels and tips
static constexpr u32 SHADES = std::size(RAMP_COLORS[0]);
static constexpr u32 BANDS = HEIGHT / HOME_BAND_HEIGHT;

// Indices in a line's colors (home_colors())
enum ColorSlot : u8
{
    SLOT_BACKGROUND, // the shade of the line's band
    SLOT_SHADOW,
    SLOT_BEVEL_LIGHT,
    SLOT_BEVEL_FACE,
    SLOT_BEVEL_DARK,
    SLOT_LINE_DARK,
    SLOT_LINE_LIGHT,
    SLOT_HIGHLIGHT, // behind the selected row of the list
    SLOT_TEXT, // by ramp and shade
    SLOTS = SLOT_TEXT + RAMPS * SHADES,
};
static_assert(SLOTS <= 32);

// The background, darkening downwards
static constexpr u32 BACKGROUND_TOP = 0x242634, BACKGROUND_BOTTOM = 0x12131A;

// The colors of the slots from SLOT_SHADOW to SLOT_TEXT: the shadow, the bevels' light, face and dark,
// the separators' dark and light, and the highlight (the last two at the top of the screen)
static constexpr u32 SLOT_COLORS[] = {SHADOW_COLOR, 0x5A5E72, 0x383B4C, 0x0C0C12, 0x0A0A10, 0x3A3D4E, 0x2A2D3D};
static_assert(std::size(SLOT_COLORS) == SLOT_TEXT - SLOT_SHADOW);

// The color of a band between those of the top and the bottom of the screen
static constexpr u32 band_color(u32 top, u32 bottom, u32 band)
{
    u32 color = 0;
    for (u32 shift = 0; shift < 24; shift += 8) {
        u32 from = (top >> shift) & 0xFF, to = (bottom >> shift) & 0xFF;
        color |= ((from * (BANDS - 1 - band) + to * band + (BANDS - 1) / 2) / (BANDS - 1)) << shift;
    }
    return color;
}

// The slots that darken downwards with the background, and their colors at the bottom
static constexpr struct
{
    ColorSlot slot;
    u32 bottom;
} DARKENING_SLOTS[] = {{SLOT_LINE_LIGHT, 0x282A38}, {SLOT_HIGHLIGHT, 0x1E202B}};

// The colors: the background's shade of each band, then those of the other slots, then the shade of
// each band of the darkening slots
static constexpr u32 DARKENING_FIRST = BANDS + SLOTS - 1;
static constexpr auto HOME_COLORS = [] {
    std::array<u32, DARKENING_FIRST + std::size(DARKENING_SLOTS) * BANDS> colors = {};
    u32 i = 0;
    for (u32 band = 0; band < BANDS; band++) {
        colors[i++] = band_color(BACKGROUND_TOP, BACKGROUND_BOTTOM, band);
    }
    for (u32 color : SLOT_COLORS) {
        colors[i++] = color;
    }
    for (const auto& ramp : RAMP_COLORS) {
        for (u32 color : ramp) {
            colors[i++] = color;
        }
    }
    for (const auto& darkening : DARKENING_SLOTS) {
        for (u32 band = 0; band < BANDS; band++) {
            colors[i++] = band_color(SLOT_COLORS[darkening.slot - SLOT_SHADOW], darkening.bottom, band);
        }
    }
    return colors;
}();
static_assert(NES_COLORS + HOME_COLORS.size() < 0xFF);

static constexpr u32 SCROLLBAR_WIDTH = 3;
static constexpr u32 SCROLLBAR_X = CONTENT_RIGHT - SCROLLBAR_WIDTH;
static constexpr u32 LIST_TOP = CONTENT_TOP;
static constexpr u32 LIST_BOTTOM = LIST_TOP + CELL_HEIGHT * LIST_ROWS;
// The selected row's highlight, and the names inside it
static constexpr u32 HIGHLIGHT_RIGHT = SCROLLBAR_X - 2;
static constexpr u32 NAME_X = PADDING + 2;
static constexpr u32 NAME_WIDTH = (HIGHLIGHT_RIGHT - 2 - NAME_X) / CELL_WIDTH * CELL_WIDTH;

// Text ends here, as a letter leaves its last pixel column empty
static constexpr u32 TEXT_RIGHT = CONTENT_RIGHT + 1;

// The list's hint row, under a separator with the same room above and below: the folder path
// on the left, then the hints on the right, if the path leaves them room
static constexpr u32 HINTS_TOP = CONTENT_BOTTOM - CELL_HEIGHT;
static constexpr u32 HINTS_SEPARATOR_TOP = (LIST_BOTTOM + HINTS_TOP - SEPARATOR_HEIGHT) / 2;
static_assert(LIST_BOTTOM < HINTS_SEPARATOR_TOP);
static constexpr const char* BACK_HINT = TEXT_ICON_B " BACK";
static constexpr const char* BOOTLOADER_HINT = MITE_FEATURE_PICO_BOOTLOADER ? TEXT_ICON_B " BOOTLOADER" : nullptr;
static constexpr const char* LOAD_HINT = TEXT_ICON_A " LOAD";
static constexpr const char* OPEN_HINT = TEXT_ICON_A " OPEN";
static constexpr u32 HINTS_GAP = 2 * CELL_WIDTH;
static constexpr u32 HINTS_WIDTH = TEXT_RIGHT - PADDING;

// A byte continuing a UTF-8 character, which names skip: a character the font lacks shows as one
// block
static bool utf8_continuation(char c)
{
    return ((u8)c & 0xC0) == 0x80;
}

// The cells of a name (a character each)
static u32 name_cells(std::string_view name)
{
    u32 cells = 0;
    for (char c : name) {
        cells += utf8_continuation(c) ? 0 : 1;
    }
    return cells;
}

static constexpr u32 SLIDE_PAUSE_FRAMES = 30; // frames at each end of a sliding name
static constexpr u32 SLIDE_FRAMES_PER_PIXEL = 2; // half a pixel per frame

static constexpr u32 OVERCLOCK_WARN_LINES = 133; // from which the value shows in red, where the label first reads +51%

// Followed by the other shortcuts
static constexpr const char* QUICK_MENU_NOTICE[] = {"WHILE IN GAME, HOLD", TEXT_ICON_START " AND PRESS " TEXT_ICON_SELECT, "TO OPEN THE QUICK MENU.", "", "OTHER SHORTCUTS:", ""};
static constexpr const char* CONTINUE_HINT = TEXT_ICON_A " CONTINUE";
// before a notice takes a button, so that a double press doesn't skip it
static constexpr u32 NOTICE_READ_FRAMES = 60;
static constexpr const char* PAIRING_NOTICE[] = {"FOR FIRST TIME PAIRING, HOLD", "SHARE + PS OR THE DEDICATED", "BUTTON ON YOUR CONTROLLER."};
// before the resolution reverts
static constexpr u32 KEEP_RESOLUTION_FRAMES = 600;

// NESMITE, the font scaled up, as wide as its letters without the last one's empty column
static constexpr const char* LOGO = "NESMITE";
static constexpr u32 LOGO_SCALE = 3;
static constexpr u32 LOGO_WIDTH = (CELL_WIDTH * text_cells(LOGO) - 1) * LOGO_SCALE;

// Draws on one line of the picture, clipping the rest, so that drawing reads as if on the whole picture.
struct LineCanvas final
{
    u32 y;
    u8* pixels;

    static u8 text_slot(Ramp ramp, u32 glyph_row)
    {
        return (u8)(SLOT_TEXT + ramp * SHADES + ramp_shade(glyph_row));
    }

    void rect(u32 x, u32 top, u32 width, u32 height, u8 slot) const
    {
        if (y - top < height) {
            memset(pixels + x, slot, width);
        }
    }

    void bevel(u32 x, u32 top, u32 width, u32 height, bool pressed) const
    {
        u8 light = pressed ? SLOT_BEVEL_DARK : SLOT_BEVEL_LIGHT;
        u8 dark = pressed ? SLOT_BEVEL_LIGHT : SLOT_BEVEL_DARK;
        rect(x, top, width, height, SLOT_BEVEL_FACE);
        rect(x, top, width, 1, light);
        rect(x, top, 1, height, light);
        rect(x, top + height - 1, width, 1, dark);
        rect(x + width - 1, top, 1, height, dark);
    }

    // A dark line over a light one
    void separator(u32 top, u32 left = PADDING, u32 right = CONTENT_RIGHT) const
    {
        rect(left, top, right - left, 1, SLOT_LINE_DARK);
        rect(left, top + 1, right - left, 1, SLOT_LINE_LIGHT);
    }

    // A glyph's row at x, within [left, right)
    void glyph_row(s32 x, u32 row, u8 glyph, Ramp ramp, s32 left, s32 right) const
    {
        u32 levels = FONT[glyph][row];
        // clipped up front, so that the loop ends after the last pixel drawn
        s32 shown = right - x;
        if (shown < (s32)CELL_WIDTH) {
            levels &= shown > 0 ? (1u << 2 * shown) - 1 : 0;
        }
        if (x < left) {
            levels >>= 2 * min(left - x, (s32)CELL_WIDTH);
            x = left;
        }
        u8 text = text_slot(ramp, row);
        for (u8* p = pixels + x; levels != 0; p++, levels >>= 2) {
            if ((levels & 3) != LEVEL_CLEAR) {
                *p = (levels & 3) == LEVEL_TEXT ? text : (u8)SLOT_SHADOW;
            }
        }
    }

    void glyph(u32 x, u32 top, u8 glyph, Ramp ramp) const
    {
        if (y - top < CELL_HEIGHT) {
            glyph_row((s32)x, y - top, glyph, ramp, 0, WIDTH);
        }
    }

    // Text at x, with its icons in icon_ramp, clipped to [x, x + width) after skipping offset pixels (for
    // sliding)
    void text_icons(u32 x, u32 top, std::string_view text, Ramp ramp, Ramp icon_ramp, u32 width, u32 offset) const
    {
        if (y - top >= CELL_HEIGHT) {
            return;
        }
        s32 right = (s32)min(x + width, WIDTH);
        s32 at = (s32)x - (s32)offset;
        for (u32 i = 0; i < text.size() && at < right; i++) {
            for (u32 cell = 0; cell < character_cells(text[i]); cell++, at += CELL_WIDTH) {
                glyph_row(at, y - top, character_glyph(text[i], cell), font_icon(text[i]) != nullptr ? icon_ramp : ramp, (s32)x, right);
            }
        }
    }

    void text(u32 x, u32 top, std::string_view text, Ramp ramp, u32 width = WIDTH, u32 offset = 0) const
    {
        text_icons(x, top, text, ramp, ramp, width, offset);
    }

    // A name (UTF-8), clipped like text, with no icons whatever its characters (and without the work
    // to find them), and a slash after a folder's
    void name(u32 x, u32 top, std::string_view name, bool folder, Ramp ramp, u32 width, u32 offset) const
    {
        if (y - top >= CELL_HEIGHT) {
            return;
        }
        s32 right = (s32)min(x + width, WIDTH);
        s32 at = (s32)x - (s32)offset;
        for (u32 i = 0; i < name.size() && at < right; i++) {
            if (!utf8_continuation(name[i])) {
                glyph_row(at, y - top, font_glyph(name[i]), ramp, (s32)x, right);
                at += CELL_WIDTH;
            }
        }
        if (folder) {
            glyph_row(at, y - top, font_glyph('/'), ramp, (s32)x, right);
        }
    }

    // A hint: text in the dim ramp, with its icons brighter
    void hint(u32 x, u32 top, std::string_view text) const
    {
        text_icons(x, top, text, RAMP_DIM, RAMP_TEXT, WIDTH, 0);
    }

    // "NES" in gray and "MITE" in amber, each glyph row in its shade
    void logo(u32 x, u32 top) const
    {
        if (y - top > 5 * LOGO_SCALE) {
            return;
        }
        for (u32 i = 0; LOGO[i] != 0; i++) {
            Ramp ramp = i < 3 ? RAMP_TEXT : RAMP_ACCENT;
            const u16* rows = FONT[font_glyph(LOGO[i])];
            for (u32 row = 2; row < 7; row++) {
                for (u32 column = 0; column < 5; column++) {
                    if ((rows[row] >> (2 * column) & 3) != LEVEL_TEXT) {
                        continue;
                    }
                    for (u32 sy = 0; sy < LOGO_SCALE; sy++) {
                        u32 px = x + (CELL_WIDTH * i + column) * LOGO_SCALE, py = top + (row - 2) * LOGO_SCALE + sy;
                        rect(px + 1, py + 1, LOGO_SCALE, 1, SLOT_SHADOW);
                        rect(px, py, LOGO_SCALE, 1, text_slot(ramp, row));
                    }
                }
            }
        }
    }
};

// The pixels a name too long for its place is slid by, frames after it got the focus: it pauses at
// each end.
static u32 slide_offset(u32 frames, u32 excess)
{
    u32 travel = SLIDE_FRAMES_PER_PIXEL * excess;
    u32 t = frames % (2 * (SLIDE_PAUSE_FRAMES + travel));
    if (t < SLIDE_PAUSE_FRAMES) {
        return 0;
    }
    t -= SLIDE_PAUSE_FRAMES;
    if (t < travel) {
        return t / SLIDE_FRAMES_PER_PIXEL;
    }
    t -= travel;
    if (t < SLIDE_PAUSE_FRAMES) {
        return excess;
    }
    t -= SLIDE_PAUSE_FRAMES;
    return excess - t / SLIDE_FRAMES_PER_PIXEL;
}

MITE_COLD std::string_view rom_title(std::string_view file_name)
{
    auto has_extension = [&](const char* extension) {
        for (u32 i = 0; i < 4; i++) {
            if ((file_name[file_name.size() - 4 + i] | 0x20) != extension[i]) {
                return false;
            }
        }
        return true;
    };
    if (file_name.size() > 4 && (has_extension(".nes") || has_extension(".fds"))) {
        file_name.remove_suffix(4);
    }
    return file_name;
}

MITE_COLD void Home::open(const RomList& roms)
{
    roms_ = &roms;
    tab_ = TAB_ROMS;
    notice_ = NOTICE_NONE;
    buttons_ = 0xFF; // those held count once pressed again
    held_frames_ = 0;
    u32 count = roms.count();
    list_focus_ = min(list_focus_, count - min(count, (u32)1));
    list_first_ = min(list_first_, list_focus_);
    fit_view();
    slide_frames_ = 0;
    hints_frames_ = 0;
    message_[0] = '\0';
}

MITE_COLD void Home::focus(u32 index)
{
    u32 count = roms_->count();
    list_focus_ = min(index, count - min(count, (u32)1));
    list_first_ = min(list_focus_ - min(list_focus_, LIST_ROWS / 2), count - min(count, LIST_ROWS));
    fit_view();
    slide_frames_ = 0;
}

MITE_COLD void Home::fit_view()
{
    u32 low = roms_->first_loaded();
    u32 high = low + roms_->loaded_count();
    list_focus_ = clamp(list_focus_, low, max(low, high - min(high, (u32)1)));
    list_first_ = max(low, min(list_first_, high - min(high, LIST_ROWS)));
    list_first_ = clamp(list_first_, list_focus_ + 1 - min(list_focus_ + 1, LIST_ROWS), list_focus_);
}

MITE_COLD u32 Home::wanted_end() const
{
    return min(wanted_first_ + LIST_ROWS, roms_->count());
}

MITE_COLD void Home::entries_loaded()
{
    list_focus_ = wanted_focus_;
    list_first_ = wanted_first_;
    fit_view();
    buttons_ = 0xFF; // those held count once pressed again, the d-pad's still repeating
    slide_frames_ = 0;
    hints_frames_ = 0;
    message_[0] = '\0';
}

MITE_COLD HomeAction Home::defer(HomeAction action)
{
    deferred_ = action;
    show_status("PLEASE WAIT...");
    hints_frames_ = 0;
    return HOME_NONE;
}

MITE_COLD void Home::show_error(const char* text)
{
    show_status(text);
    message_ramp_ = RAMP_ERROR;
}

MITE_COLD void Home::show_status(const char* text)
{
    snprintf(message_, sizeof(message_), "%s", text);
    message_ramp_ = RAMP_TEXT;
    hints_frames_ = 0;
}

MITE_COLD HomeAction Home::update(u8 raw_buttons, Settings& settings)
{
    if (deferred_ != HOME_NONE) {
        HomeAction action = deferred_;
        deferred_ = HOME_NONE;
        return action;
    }
    u8 buttons = menu_input(raw_buttons, settings);
    u32 pressed = buttons & ~buttons_;
    buttons_ = buttons;
    held_frames_ = (u16)dpad_held_frames(held_frames_, buttons, pressed);
    u32 vertical = buttons & (BUTTON_UP | BUTTON_DOWN);
    u32 horizontal = buttons & (BUTTON_LEFT | BUTTON_RIGHT);
    slide_frames_ = (u16)min(slide_frames_ + 1, 0xFFFF);
    hints_frames_ = (u16)min(hints_frames_ + 1, 0xFFFF);
    if (pressed != 0 && message_[0] != '\0') {
        message_[0] = '\0';
        hints_frames_ = 0;
    }

    if (notice_ != NOTICE_NONE) {
        notice_frames_ = (u16)min(notice_frames_ + 1, 0xFFFF);
        if (notice_ == NOTICE_BT_PAIRING) {
            if (notice_frames_ <= NOTICE_READ_FRAMES || (pressed & BUTTON_B) == 0) {
                return HOME_NONE;
            }
            notice_ = NOTICE_NONE;
            return HOME_STOP_PAIRING;
        }
        bool keep_resolution = notice_ == NOTICE_KEEP_RESOLUTION;
        // back to the one before, shown in the setting
        auto revert_resolution = [&] {
            settings.resolution = kept_resolution_;
            output_resolution = kept_resolution_;
            notice_ = NOTICE_NONE;
            tab_ = TAB_SETTINGS;
            settings_focus_ = SETTING_RESOLUTION;
            return HOME_CHANGE_RESOLUTION;
        };
        if (keep_resolution && notice_frames_ >= KEEP_RESOLUTION_FRAMES) {
            return revert_resolution();
        }
        if (notice_frames_ <= NOTICE_READ_FRAMES) {
            return HOME_NONE;
        }
        if (keep_resolution && (pressed & BUTTON_B) != 0) {
            return revert_resolution();
        }
        if ((pressed & BUTTON_A) == 0) {
            return HOME_NONE;
        }
        if (keep_resolution) {
            notice_ = NOTICE_NONE;
            return HOME_SAVE_SETTINGS;
        }
        // the notice stays while the game loads, until open()
        settings.quick_menu_notice_seen = true;
        return HOME_START_ROM;
    }
    // the resolution changes on A, or once the setting loses the focus
    bool resolution_changed = tab_ == TAB_SETTINGS && focusable_setting(settings, settings_focus_, false) == SETTING_RESOLUTION && settings.resolution != output_resolution;
    auto try_resolution = [&] {
        kept_resolution_ = output_resolution;
        output_resolution = settings.resolution;
        notice_ = NOTICE_KEEP_RESOLUTION;
        notice_frames_ = 0;
        return HOME_CHANGE_RESOLUTION;
    };
    if ((pressed & BUTTON_SELECT) != 0) {
        HomeAction action = resolution_changed ? try_resolution() : tab_ == TAB_SETTINGS ? HOME_SAVE_SETTINGS
                                                                                         : HOME_NONE;
        tab_ = (Tab)wrap_step(tab_, TABS, true);
        return action;
    }
    if (tab_ == TAB_ROMS && (pressed & BUTTON_B) != 0) {
        if (roms_->has_parent()) {
            return HOME_PARENT_FOLDER;
        }
        if (MITE_FEATURE_PICO_BOOTLOADER) {
            return HOME_RETURN_TO_BOOTLOADER;
        }
    }
    if (tab_ == TAB_ROMS && roms_->count() != 0) {
        u32 count = roms_->count();
        u32 focus = list_focus_;
        u32 first = list_first_;
        if ((pressed & BUTTON_A) != 0) {
            if (roms_->kind(focus) != ROM_ENTRY_ROM) {
                return HOME_OPEN_FOLDER;
            }
            if (!settings.quick_menu_notice_seen) {
                notice_ = NOTICE_QUICK_MENU;
                notice_frames_ = 0;
                return HOME_NONE;
            }
            return HOME_START_ROM;
        }
        if (vertical != 0) {
            hold_step(focus, (vertical & BUTTON_DOWN) != 0, held_frames_, LIST_REPEAT_FRAMES, [&](u32 entry, bool down) {
                return wrap_step(entry, count, down);
            });
        } else if (horizontal != 0) {
            // a page, the view moving along
            auto page = [&](u32 entry, bool right) {
                return right ? (entry == count - 1 ? 0 : min(entry + LIST_ROWS, count - 1)) : (entry == 0 ? count - 1 : entry - min(entry, LIST_ROWS));
            };
            if (hold_step(focus, (horizontal & BUTTON_RIGHT) != 0, held_frames_, LIST_REPEAT_FRAMES, page)) {
                first = (u32)clamp((s32)first + (s32)focus - (s32)list_focus_, (s32)0, (s32)(count - min(count, LIST_ROWS)));
            }
        }
        first = clamp(first, focus + 1 - min(focus + 1, LIST_ROWS), focus);
        u32 loaded = roms_->first_loaded();
        if (first < loaded || min(first + LIST_ROWS, count) > loaded + roms_->loaded_count()) {
            wanted_focus_ = focus;
            wanted_first_ = first;
            return defer(HOME_LOAD_ENTRIES);
        }
        list_first_ = first;
        if (focus != list_focus_) {
            // the path below slides from its start again if it changed with the focus
            if (roms_->path(focus) != roms_->path(list_focus_)) {
                hints_frames_ = 0;
            }
            list_focus_ = focus;
            slide_frames_ = 0;
        }
        return HOME_NONE;
    }
    if (tab_ != TAB_SETTINGS) {
        return HOME_NONE;
    }
    settings_focus_ = (u8)focusable_setting(settings, settings_focus_, false);
    bool moved = false;
    if (vertical != 0) {
        moved = hold_step(settings_focus_, (vertical & BUTTON_DOWN) != 0, held_frames_, MENU_REPEAT_FRAMES, [&](u32 setting, bool down) {
            return step_setting(settings, setting, false, down);
        });
    } else {
        change_setting(settings, settings_focus_, buttons, pressed, held_frames_);
    }
    if (resolution_changed && (moved || (pressed & BUTTON_A) != 0)) {
        return try_resolution();
    }
    if (settings_focus_ == SETTING_BT_PAIRING && (pressed & BUTTON_A) != 0 && bluetooth.pairing_offered()) {
        if ((buttons & BUTTON_START) != 0) {
            return HOME_FORGET_PAIRINGS;
        }
        notice_ = NOTICE_BT_PAIRING;
        notice_frames_ = 0;
        return HOME_PAIR_BLUETOOTH;
    }
    return HOME_NONE;
}

MITE_COLD void Home::draw_line(u32 y, u8* pixels, const Settings& settings) const
{
    static constexpr const char* TAB_LABELS[TABS] = {"ROMS", "SETTINGS", "ABOUT"};
    LineCanvas c = {y, pixels};
    memset(pixels, SLOT_BACKGROUND, WIDTH);

    u32 x = PADDING;
    for (u32 i = 0; i < TABS; i++) {
        u32 width = CELL_WIDTH * (u32)strlen(TAB_LABELS[i]) + 9;
        c.bevel(x, TABS_TOP, width, TABS_HEIGHT, i == tab_);
        c.text(x + 5, TABS_TOP + 3, TAB_LABELS[i], i == tab_ ? RAMP_ACCENT : RAMP_TEXT);
        x += width + 4;
    }
    static constexpr const char* NEXT_TAB = TEXT_ICON_SELECT " TAB";
    c.hint(TEXT_RIGHT - CELL_WIDTH * text_cells(NEXT_TAB), TABS_TOP + 3, NEXT_TAB);
    c.separator(SEPARATOR_TOP);

    // The row at the bottom, under a separator: a text on the left, sliding if too long, then the hints
    // for A and B on the right (each if any), if the text leaves them room. Or the message, if any.
    auto hints_row = [&](std::string_view text, const char* a_hint, const char* b_hint) {
        c.separator(HINTS_SEPARATOR_TOP);
        auto row_text = [&](std::string_view text, Ramp ramp) {
            u32 width = CELL_WIDTH * name_cells(text);
            u32 excess = width - min(width, HINTS_WIDTH);
            c.name(PADDING, HINTS_TOP, text, false, ramp, HINTS_WIDTH, excess != 0 ? slide_offset(hints_frames_, excess) : 0);
        };
        if (message_[0] != '\0') {
            row_text(message_, message_ramp_);
            return;
        }
        u32 hints_x = TEXT_RIGHT;
        auto place_hint = [&](const char* hint) {
            hints_x -= hint != nullptr ? CELL_WIDTH * text_cells(hint) + (hints_x != TEXT_RIGHT ? HINTS_GAP : 0) : 0;
            return hints_x;
        };
        u32 a_x = place_hint(a_hint);
        u32 b_x = place_hint(b_hint);
        row_text(text, RAMP_DIM);
        if (PADDING + CELL_WIDTH * name_cells(text) + HINTS_GAP <= hints_x) {
            for (auto [hint, x] : {std::pair(a_hint, a_x), std::pair(b_hint, b_x)}) {
                if (hint != nullptr) {
                    c.hint(x, HINTS_TOP, hint);
                }
            }
        }
    };

    auto centered = [&](u32 top, const char* text, Ramp ramp = RAMP_TEXT) {
        c.text((WIDTH - CELL_WIDTH * text_cells(text)) / 2, top, text, ramp);
    };
    if (notice_ == NOTICE_KEEP_RESOLUTION) {
        char countdown[24];
        snprintf(countdown, sizeof(countdown), "REVERTING IN %u", (uint)((KEEP_RESOLUTION_FRAMES - min((u32)notice_frames_, KEEP_RESOLUTION_FRAMES) + 59) / 60));
        u32 top = (CONTENT_TOP + HINTS_SEPARATOR_TOP - 3 * CELL_HEIGHT) / 2;
        centered(top, "KEEP THIS RESOLUTION?");
        centered(top + 2 * CELL_HEIGHT, countdown);
        hints_row({}, TEXT_ICON_A " OK", TEXT_ICON_B " CANCEL");
        return;
    }
    if (notice_ == NOTICE_BT_PAIRING) {
        // the instructions and the status, as a block above the row of hints, between the devices a row
        // above and the name of the gamepad that connected below
        u32 top = (CONTENT_TOP + HINTS_SEPARATOR_TOP - CELL_HEIGHT * (u32)(std::size(PAIRING_NOTICE) + 2)) / 2;
        char devices[40];
        snprintf(devices, sizeof(devices), "%u BLUETOOTH DEVICE%s CONNECTED", (uint)bluetooth.connected, bluetooth.connected == 1 ? "" : "S");
        centered(top - 2 * CELL_HEIGHT, devices);
        for (const char* text : PAIRING_NOTICE) {
            centered(top, text);
            top += CELL_HEIGHT;
        }
        top += CELL_HEIGHT;
        // off for a frame, until the frontend starts the search
        static constexpr const char* STEPS[] = {"", "SEARCHING...", "PAIRING...", "PAIRED", "CONNECTED", "DISCONNECTED"};
        static constexpr Ramp STEP_RAMPS[] = {RAMP_TEXT, RAMP_TEXT, RAMP_TEXT, RAMP_ACCENT, RAMP_ACCENT, RAMP_ERROR};
        centered(top, STEPS[bluetooth.step], STEP_RAMPS[bluetooth.step]);
        // a long name slides, a cell in from each side
        static constexpr u32 NAME_ROW_WIDTH = HINTS_WIDTH - 2 * CELL_WIDTH;
        std::string_view name = bluetooth.step >= PAIRING_PAIRED ? bluetooth.name : "";
        u32 width = CELL_WIDTH * name_cells(name);
        u32 excess = width - min(width, NAME_ROW_WIDTH);
        c.name(excess != 0 ? PADDING + CELL_WIDTH : (WIDTH - width) / 2, top + CELL_HEIGHT, name, false, RAMP_TEXT, NAME_ROW_WIDTH,
            excess != 0 ? slide_offset(notice_frames_, excess) : 0);
        hints_row({}, nullptr, bluetooth.step >= PAIRING_PAIRED ? TEXT_ICON_B " CLOSE" : TEXT_ICON_B " CANCEL");
        return;
    }
    if (notice_ == NOTICE_QUICK_MENU) {
        // above the row of hints, half a row above the middle, the shortcuts' lines as a block
        u32 top = (CONTENT_TOP + HINTS_SEPARATOR_TOP - CELL_HEIGHT * (u32)(std::size(QUICK_MENU_NOTICE) + std::size(SHORTCUTS))) / 2;
        for (const char* line : QUICK_MENU_NOTICE) {
            centered(top, line);
            top += CELL_HEIGHT;
        }
        // but the quick menu's, told above
        static constexpr u32 SHORTCUTS_X = (WIDTH - CELL_WIDTH * shortcut_table_cells(1)) / 2;
        layout_shortcuts(1, [&](u32 cell, u32 row, const char* text) {
            c.text(SHORTCUTS_X + CELL_WIDTH * cell, top + CELL_HEIGHT * row, text, RAMP_TEXT);
        });
        hints_row({}, CONTINUE_HINT, nullptr);
        return;
    }

    switch (tab_) {
    case TAB_ROMS: {
        u32 count = roms_->count();
        if (count == 0) {
            c.text(NAME_X, LIST_TOP, "NO ROMS FOUND", RAMP_DIM);
        }
        // only one row of the list is on the line
        if (y >= LIST_TOP) {
            u32 row = (y - LIST_TOP) / CELL_HEIGHT;
            u32 index = list_first_ + row;
            if (row < LIST_ROWS && index < count) {
                u32 top = LIST_TOP + CELL_HEIGHT * row;
                bool focused = index == list_focus_;
                Ramp ramp = focused ? RAMP_ACCENT : RAMP_TEXT;
                if (focused) {
                    c.rect(PADDING, top, HIGHLIGHT_RIGHT - PADDING, CELL_HEIGHT, SLOT_HIGHLIGHT);
                }
                RomEntryKind kind = roms_->kind(index);
                bool folder = kind == ROM_ENTRY_FOLDER;
                std::string_view name = roms_->title(index);
                u32 name_width = CELL_WIDTH * (name_cells(name) + (folder ? 1 : 0));
                u32 excess = name_width - min(name_width, NAME_WIDTH);
                c.name(NAME_X, top, name, folder, ramp, NAME_WIDTH, focused && excess != 0 ? slide_offset(slide_frames_, excess) : 0);
            }
        }
        // the scroll bar's track, and its thumb over the rows shown
        if (count > LIST_ROWS) {
            static constexpr u32 TRACK_HEIGHT = CELL_HEIGHT * LIST_ROWS;
            u32 thumb_height = max(TRACK_HEIGHT * LIST_ROWS / count, (u32)6);
            c.rect(SCROLLBAR_X, LIST_TOP, SCROLLBAR_WIDTH, TRACK_HEIGHT, SLOT_LINE_DARK);
            c.bevel(SCROLLBAR_X, LIST_TOP + (TRACK_HEIGHT - thumb_height) * list_first_ / (count - LIST_ROWS), SCROLLBAR_WIDTH, thumb_height, false);
        }
        const char* a_hint = count == 0 ? nullptr : roms_->kind(list_focus_) != ROM_ENTRY_ROM ? OPEN_HINT
                                                                                              : LOAD_HINT;
        hints_row(roms_->path(list_focus_), a_hint, roms_->has_parent() ? BACK_HINT : BOOTLOADER_HINT);
        break;
    }
    case TAB_SETTINGS: {
        static constexpr u32 VALUE_X = LABEL_X + 19 * CELL_WIDTH;
        u32 focus = focusable_setting(settings, settings_focus_, false);
        u32 top = CONTENT_TOP;
        for (u32 i = 0; i < SETTING_COUNT; i++) {
            if (!setting_listed(settings, i, false)) {
                continue;
            }
            const SettingEntry& entry = SETTING_ENTRIES[i];
            // a group's name in dim, after a blank row, followed by a line
            if (entry.heading != nullptr) {
                top += CELL_HEIGHT;
                c.text(LABEL_X, top, entry.heading, RAMP_DIM);
                c.separator(top + 4, LABEL_X + CELL_WIDTH * (u32)strlen(entry.heading) + 6, CONTENT_RIGHT);
                top += 14;
            }
            // written only on the lines that show it; a warned value stays red when focused, while the
            // label and arrows turn amber
            if (y - top < CELL_HEIGHT) {
                bool dimmed = i == SETTING_BT_PAIRING && !bluetooth.pairing_offered();
                Ramp ramp = i == focus ? RAMP_ACCENT : (dimmed ? RAMP_DIM : RAMP_TEXT);
                c.text(LABEL_X, top, entry.label, ramp);
                if (!entry.action) {
                    char text[SETTING_TEXT_CAPACITY];
                    const char* value = setting_text(settings, i, text);
                    bool warn = i == SETTING_OVERCLOCK_LINES && settings.overclock_lines >= OVERCLOCK_WARN_LINES;
                    c.text(VALUE_X, top, value, warn ? RAMP_ERROR : ramp);
                    if (i == focus) {
                        c.glyph(VALUE_X - 2 * CELL_WIDTH, top, GLYPH_LARROW, ramp);
                        c.glyph(VALUE_X + CELL_WIDTH * ((u32)strlen(value) + 1), top, GLYPH_RARROW, ramp);
                    }
                }
            }
            top += CELL_HEIGHT;
        }
        const SettingEntry& focused = SETTING_ENTRIES[focus];
        if (focus == SETTING_BT_PAIRING && !bluetooth.pairing_offered()) {
            c.hint(LABEL_X, CONTENT_BOTTOM - CELL_HEIGHT, bluetooth.on ? "NEEDS AN SD CARD." : "BLUETOOTH IS OFF.");
        } else {
            for (u32 j = 0; j < focused.tip_lines; j++) {
                c.hint(LABEL_X, CONTENT_BOTTOM - CELL_HEIGHT * (focused.tip_lines - j), focused.tip[j]);
            }
        }
        break;
    }
    case TAB_ABOUT: {
        static constexpr u32 ABOUT_TOP = CONTENT_TOP + 6 * CELL_HEIGHT - 4;
        static constexpr struct
        {
            u8 row;
            Ramp ramp;
            const char* text;
        } LINES[] = {
            {0, RAMP_TEXT, "V" MITE_VERSION},
            {3, RAMP_TEXT, "NOSTALGIA EMULATION SOFTWARE"},
            {4, RAMP_TEXT, "FOR MICROCONTROLLERS"},
            {6, RAMP_TEXT, "COPYRIGHT 2026 VALENTIN MILEA"},
            {8, RAMP_DIM, "PROVIDED AS IS, WITHOUT WARRANTY OF"},
            {9, RAMP_DIM, "ANY KIND. NESMITE IS NOT AFFILIATED"},
            {10, RAMP_DIM, "WITH OR ENDORSED BY NINTENDO."},
        };
        auto centered = [&](u32 row, const char* text, Ramp ramp) {
            c.text((WIDTH - CELL_WIDTH * (u32)strlen(text)) / 2, ABOUT_TOP + CELL_HEIGHT * row, text, ramp);
        };
        c.logo((WIDTH - LOGO_WIDTH) / 2, ABOUT_TOP - 28);
        for (const auto& line : LINES) {
            centered(line.row, line.text, line.ramp);
        }
        if (build_info != nullptr) {
            centered(1, build_info, RAMP_TEXT);
        }
        break;
    }
    default:
        break;
    }
}

MITE_COLD ScanlineColors home_colors(u32 y)
{
    ScanlineColors colors = {};
    colors.colors[SLOT_BACKGROUND] = (u8)(NES_COLORS + y / HOME_BAND_HEIGHT);
    for (u32 slot = 1; slot < SLOTS; slot++) {
        colors.colors[slot] = (u8)(NES_COLORS + BANDS - 1 + slot);
    }
    for (u32 i = 0; i < std::size(DARKENING_SLOTS); i++) {
        colors.colors[DARKENING_SLOTS[i].slot] = (u8)(NES_COLORS + DARKENING_FIRST + i * BANDS + y / HOME_BAND_HEIGHT);
    }
    return colors;
}

MITE_COLD void select_home_palette()
{
    ui_palette = HOME_COLORS.data();
}

} // namespace mite
