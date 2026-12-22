// PS5Term - the app's colours, shared by the files that draw its screens. GPL-3.0-or-later
#pragma once
#include "demo_renderer.hpp"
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
} // namespace term::style
