// PS5Term - the app's colours, shared by the files that draw its screens. GPL-3.0-or-later
#pragma once
#include "demo_renderer.hpp"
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
// The current theme (app_style.cpp). `cyan` is the accent, whatever its colour.
extern Color bg, surface, edge, text, muted, cyan, blue, selection_bg, hover_bg, red, amber;
// Input-line and status colours by index: muted, red, accent, amber, blue, purple, accent, text.
extern Color palette[8];
} // namespace term::style
