// PS5Term - the app's colours, shared by the files that draw its screens. GPL-3.0-or-later
#pragma once
#include "demo_renderer.hpp"
#include <initializer_list>
#include <string_view>
namespace term::style
{
using ps5::demo::Color;
constexpr Color rgb(unsigned r, unsigned g, unsigned b) noexcept
{
    return static_cast<Color>(0xff000000U | b << 16 | g << 8 | r);
}
constexpr unsigned to_unsigned(int value) noexcept
{
    return value < 0 ? 0 : static_cast<unsigned>(value);
}
// Themes: the app's screens and the terminal's own colours change together. The choice is
// Settings > Theme, saved in /data/ps5term/theme.
inline constexpr unsigned theme_count = 5;
std::string_view theme_name(unsigned theme) noexcept; // English; tr() it where drawn
void apply_theme(unsigned theme) noexcept;            // out of range: the first
unsigned current_theme() noexcept;
struct TerminalColors
{
    unsigned char foreground[3], ansi[16][3]; // the background is the panel behind the text
};
const TerminalColors &terminal_colors() noexcept;
// The current theme (app_style.cpp). `cyan` is the accent, whatever its colour.
extern Color bg, surface, edge, text, muted, cyan, blue, selection_bg, hover_bg, red, amber;
// Input-line and status colours by index: muted, red, accent, amber, blue, purple, accent, text.
extern Color palette[8];
// Made from the theme: a button's face, the background's top edge.
extern Color raised, bg_top;
Color blend(Color from, Color to, unsigned alpha) noexcept; // alpha 0..255

// ---- The pieces every screen is made of (app_ui.cpp) ----
enum class Icon : unsigned char
{
    none,
    tools,
    keyboard,
    split,
    stop,
    restart,
    settings,
    guide,
    plus,
    close,
    folder,
    linux,
    computer,
    pad,
    prompt,
    warning,
    heart
};
constexpr unsigned icon_size = 24;
void draw_icon(ps5::demo::Canvas &c, Icon icon, unsigned x, unsigned y, Color color) noexcept;
void backdrop(ps5::demo::Canvas &c) noexcept; // the whole screen's background
void title_bar(ps5::demo::Canvas &c, std::string_view title) noexcept; // logo, screen's name
void card(ps5::demo::Canvas &c, int x, int y, int w, int h) noexcept;
// A floating panel over a dimmed screen. `opened` is 0..255, how far it has come in.
void panel(ps5::demo::Canvas &c, int x, int y, int w, int h, unsigned opened) noexcept;
// The largest of the 20, 16 and 12 pixel sizes in which the text fits, at most `largest`.
unsigned fitting(std::string_view text, int width, unsigned largest = 4) noexcept;
struct ButtonLook
{
    Icon icon = Icon::none;
    unsigned style = 4; // the largest text size
    bool lit = false;   // focused, or under the pointer
    bool ring = false;  // focused with keys: an outline as well
    bool on = false;    // filled with the accent: a switch that is on, the main choice
    bool centered = false;
};
void draw_button(ps5::demo::Canvas &c, int x, int y, int w, int h, std::string_view label,
                 Color color, const ButtonLook &look) noexcept;
void draw_switch(ps5::demo::Canvas &c, int x, int y, bool on) noexcept; // 76x40
// A small rounded label; returns its width. `x` is its right edge when `from_right`.
int chip(ps5::demo::Canvas &c, int x, int y, std::string_view label, Color dot,
         bool from_right) noexcept;
// A key as it looks on the controller or the keyboard: "Triangle", "L2+Circle", "Ctrl+Shift+P",
// "D-pad". 32 pixels high; returns its width.
int keycap(ps5::demo::Canvas &c, int x, int y, std::string_view key) noexcept;
struct KeyHint
{
    std::string_view key, label; // the label in the current language
};
// Keys with what they do, in one line; what does not fit is left out.
void key_hints(ps5::demo::Canvas &c, int x, int y, std::initializer_list<KeyHint> hints,
               int right = 1856) noexcept;
} // namespace term::style
