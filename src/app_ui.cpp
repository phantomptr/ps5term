// PS5Term - the pieces every screen is made of. GPL-3.0-or-later
//
// Buttons, cards, panels, icons and the keys as they look on the controller. They only draw:
// where things are and what a press does belongs to each screen.
#include "app_style.hpp"
#include "i18n.hpp"
#include "text_metrics.hpp"
#include <algorithm>
#include <cstdlib>
namespace term::style
{
namespace
{
constexpr unsigned key_height = 32;
unsigned width_of(std::string_view label, unsigned style) noexcept
{
    return static_cast<unsigned>(i18n::cells(label)) * text_metrics::advance(style);
}
unsigned middle(int y, int h, unsigned style) noexcept
{
    return to_unsigned(y + (h - static_cast<int>(text_metrics::height(style))) / 2);
}
// The four shapes, in the colours they have on the controller.
bool shape(ps5::demo::Canvas &c, std::string_view key, int x, int y) noexcept
{
    const auto draw = [&](auto &&sign)
    {
        c.circle(to_unsigned(x + 16), to_unsigned(y + 16), 16, raised);
        sign();
        return true;
    };
    if (key == "Triangle")
        return draw(
            [&]
            {
                const auto color = rgb(84, 214, 170);
                c.line(x + 16, y + 8, x + 24, y + 21, 2, color);
                c.line(x + 24, y + 21, x + 8, y + 21, 2, color);
                c.line(x + 8, y + 21, x + 16, y + 8, 2, color);
            });
    if (key == "Circle")
        return draw(
            [&] { c.ring(to_unsigned(x + 16), to_unsigned(y + 16), 9, 2, rgb(255, 118, 118)); });
    if (key == "Cross")
        return draw(
            [&]
            {
                const auto color = rgb(130, 170, 255);
                c.line(x + 10, y + 10, x + 22, y + 22, 2, color);
                c.line(x + 22, y + 10, x + 10, y + 22, 2, color);
            });
    if (key == "Square")
        return draw(
            [&] {
                c.outline(to_unsigned(x + 9), to_unsigned(y + 9), 15, 15, 2, 2, rgb(236, 142, 214));
            });
    if (key == "D-pad")
    {
        c.rounded(to_unsigned(x + 11), to_unsigned(y + 2), 10, 28, 3, muted);
        c.rounded(to_unsigned(x + 2), to_unsigned(y + 11), 28, 10, 3, muted);
        c.rounded(to_unsigned(x + 13), to_unsigned(y + 13), 6, 6, 3, raised);
        return true;
    }
    return false;
}
int one_key(ps5::demo::Canvas &c, int x, int y, std::string_view key) noexcept
{
    if (shape(c, key, x, y))
        return key_height;
    const unsigned width = std::max(key_height, width_of(key, 2) + 18);
    // A key seen from the front: a darker edge below.
    c.rounded(to_unsigned(x), to_unsigned(y), width, key_height, 8, edge);
    c.rounded(to_unsigned(x), to_unsigned(y), width, key_height - 3, 8, raised);
    c.outline(to_unsigned(x), to_unsigned(y), width, key_height, 8, 1, edge);
    c.text(to_unsigned(x) + (width - width_of(key, 2)) / 2, to_unsigned(y) + 5, key, 2, text);
    return static_cast<int>(width);
}
} // namespace

void draw_icon(ps5::demo::Canvas &c, Icon icon, unsigned left, unsigned top, Color color) noexcept
{
    const int x = static_cast<int>(left), y = static_cast<int>(top);
    switch (icon)
    {
    case Icon::none:
        break;
    case Icon::tools:
        for (unsigned i = 0; i < 4; ++i)
            c.rounded(left + 3 + (i % 2) * 10, top + 3 + (i / 2) * 10, 8, 8, 2, color);
        break;
    case Icon::keyboard:
        c.outline(left + 1, top + 5, 22, 15, 3, 2, color);
        for (unsigned i = 0; i < 4; ++i)
            c.rectangle(left + 5 + i * 4, top + 9, 2, 2, color);
        c.rectangle(left + 7, top + 14, 10, 2, color);
        break;
    case Icon::split:
        c.outline(left + 2, top + 4, 20, 16, 3, 2, color);
        c.rectangle(left + 11, top + 5, 2, 14, color);
        break;
    case Icon::stop:
        c.rounded(left + 5, top + 5, 14, 14, 3, color);
        break;
    case Icon::restart:
        c.ring(left + 12, top + 12, 9, 2, color);
        c.line(x + 21, y + 4, x + 21, y + 10, 2, color);
        c.line(x + 21, y + 10, x + 15, y + 10, 2, color);
        break;
    case Icon::settings:
        for (int i = 0; i < 3; ++i) // Three sliders.
        {
            c.line(x + 3, y + 5 + i * 7, x + 21, y + 5 + i * 7, 2, color);
            c.circle(left + (i == 1 ? 16 : 8), top + 5 + static_cast<unsigned>(i) * 7, 3, color);
        }
        break;
    case Icon::guide:
        c.ring(left + 12, top + 12, 11, 2, color);
        c.text(left + 7, top + 2, "?", 2, color);
        break;
    case Icon::plus:
        c.line(x + 12, y + 5, x + 12, y + 19, 2, color);
        c.line(x + 5, y + 12, x + 19, y + 12, 2, color);
        break;
    case Icon::close:
        c.line(x + 7, y + 7, x + 17, y + 17, 2, color);
        c.line(x + 17, y + 7, x + 7, y + 17, 2, color);
        break;
    case Icon::folder:
        c.rounded(left + 2, top + 4, 10, 6, 2, color);
        c.outline(left + 2, top + 7, 20, 14, 3, 2, color);
        break;
    case Icon::linux: // A processor.
        c.outline(left + 5, top + 5, 14, 14, 3, 2, color);
        c.rounded(left + 9, top + 9, 6, 6, 1, color);
        for (unsigned i = 0; i < 3; ++i)
        {
            c.rectangle(left + 8 + i * 4, top + 1, 1, 4, color);
            c.rectangle(left + 8 + i * 4, top + 19, 1, 4, color);
            c.rectangle(left + 1, top + 8 + i * 4, 4, 1, color);
            c.rectangle(left + 19, top + 8 + i * 4, 4, 1, color);
        }
        break;
    case Icon::computer:
        c.outline(left + 2, top + 3, 20, 14, 3, 2, color);
        c.rectangle(left + 7, top + 20, 10, 2, color);
        break;
    case Icon::pad:
        c.outline(left + 1, top + 6, 22, 13, 6, 2, color);
        c.rectangle(left + 6, top + 12, 5, 1, color);
        c.rectangle(left + 8, top + 10, 1, 5, color);
        c.circle(left + 16, top + 12, 2, color);
        break;
    case Icon::prompt:
        c.line(x + 4, y + 7, x + 10, y + 12, 2, color);
        c.line(x + 10, y + 12, x + 4, y + 17, 2, color);
        c.rectangle(left + 12, top + 17, 9, 2, color);
        break;
    case Icon::warning:
        c.line(x + 12, y + 3, x + 22, y + 21, 2, color);
        c.line(x + 22, y + 21, x + 2, y + 21, 2, color);
        c.line(x + 2, y + 21, x + 12, y + 3, 2, color);
        c.rectangle(left + 11, top + 9, 2, 6, color);
        c.rectangle(left + 11, top + 17, 2, 2, color);
        break;
    case Icon::heart:
        c.circle(left + 7, top + 8, 5, color);
        c.circle(left + 17, top + 8, 5, color);
        for (int i = 0; i < 6; ++i) // Strokes from both sides to the tip fill it.
        {
            c.line(x + 4 + i * 2, y + 11 - i / 2, x + 12, y + 20, 2, color);
            c.line(x + 20 - i * 2, y + 11 - i / 2, x + 12, y + 20, 2, color);
        }
        break;
    }
}

void backdrop(ps5::demo::Canvas &c) noexcept
{
    c.gradient(0, 540, bg_top, bg);
    c.rectangle(0, 540, 1920, 540, bg);
}

void title_bar(ps5::demo::Canvas &c, std::string_view title) noexcept
{
    c.glow(64, 28, 52, 52, 14, 18, cyan, 46);
    c.rounded(64, 28, 52, 52, 14, cyan);
    c.line(78, 44, 87, 54, 3, bg);
    c.line(87, 54, 78, 64, 3, bg);
    c.line(92, 65, 103, 65, 3, bg);
    c.text(136, 40, title, 3, text);
}

void card(ps5::demo::Canvas &c, int x, int y, int w, int h) noexcept
{
    c.rounded(to_unsigned(x), to_unsigned(y), to_unsigned(w), to_unsigned(h), 16, surface);
    c.outline(to_unsigned(x), to_unsigned(y), to_unsigned(w), to_unsigned(h), 16, 1, edge);
}

void panel(ps5::demo::Canvas &c, int x, int y, int w, int h, unsigned opened) noexcept
{
    c.shade(bg, opened * 160 / 255);
    c.glow(to_unsigned(x), to_unsigned(y), to_unsigned(w), to_unsigned(h), 20, 36, rgb(0, 0, 0),
           opened * 130 / 255);
    c.rounded(to_unsigned(x), to_unsigned(y), to_unsigned(w), to_unsigned(h), 20, surface);
    c.outline(to_unsigned(x), to_unsigned(y), to_unsigned(w), to_unsigned(h), 20, 1,
              blend(edge, cyan, 60));
}

unsigned fitting(std::string_view label, int width, unsigned largest) noexcept
{
    if (largest == 3 && static_cast<int>(width_of(label, 3)) <= width)
        return 3;
    if (largest >= 3 && static_cast<int>(width_of(label, 4)) <= width)
        return 4;
    return largest >= 2 && static_cast<int>(width_of(label, 2)) <= width ? 2 : 1;
}

void draw_button(ps5::demo::Canvas &c, int x, int y, int w, int h, std::string_view label,
                 Color color, const ButtonLook &look) noexcept
{
    const auto ux = to_unsigned(x), uy = to_unsigned(y), uh = to_unsigned(h);
    const int inset = look.icon == Icon::none ? 14 : 14 + static_cast<int>(icon_size) + 8;
    const unsigned style = fitting(label, w - inset - 12, look.style);
    // A translation too long even in the smallest size widens the button, never loses its end.
    const auto uw = std::max(to_unsigned(w), width_of(label, style) + to_unsigned(inset) + 12);
    if (look.ring)
        c.glow(ux, uy, uw, uh, 10, 12, cyan, 70);
    c.rounded(ux, uy, uw, uh, 10, look.on ? cyan : look.lit ? hover_bg : raised);
    if (look.ring)
        c.outline(ux, uy, uw, uh, 10, 2, look.on ? text : cyan);
    const auto ink = look.on ? bg : look.lit ? text : color;
    unsigned at = ux + to_unsigned(inset);
    if (look.centered)
        at = ux + (uw - width_of(label, style)) / 2;
    if (look.icon != Icon::none)
        draw_icon(c, look.icon, ux + 14, uy + (uh - icon_size) / 2, look.on ? bg : cyan);
    c.text(at, middle(y, h, style), label, style, ink);
}

void draw_switch(ps5::demo::Canvas &c, int x, int y, bool on) noexcept
{
    c.rounded(to_unsigned(x), to_unsigned(y), 76, 40, 20, on ? cyan : edge);
    c.circle(to_unsigned(x + (on ? 56 : 20)), to_unsigned(y + 20), 15, on ? bg : muted);
}

int chip(ps5::demo::Canvas &c, int x, int y, std::string_view label, Color dot,
         bool from_right) noexcept
{
    const int width = static_cast<int>(width_of(label, 2)) + 46;
    if (from_right)
        x -= width;
    c.rounded(to_unsigned(x), to_unsigned(y), to_unsigned(width), 36, 18, surface);
    c.outline(to_unsigned(x), to_unsigned(y), to_unsigned(width), 36, 18, 1, edge);
    c.circle(to_unsigned(x + 18), to_unsigned(y + 18), 5, dot);
    c.text(to_unsigned(x + 32), to_unsigned(y + 8), label, 2, text);
    return width;
}

int keycap(ps5::demo::Canvas &c, int x, int y, std::string_view key) noexcept
{
    // Controller buttons pressed together are shown one by one; a keyboard's are one label.
    if (const auto plus = key.find('+');
        plus != std::string_view::npos && plus && key.substr(0, plus) == "L2")
    {
        const int first = one_key(c, x, y, key.substr(0, plus));
        c.text(to_unsigned(x + first + 4), to_unsigned(y + 6), "+", 2, muted);
        return first + 18 + one_key(c, x + first + 18, y, key.substr(plus + 1));
    }
    return one_key(c, x, y, key);
}

void key_hints(ps5::demo::Canvas &c, int x, int y, std::initializer_list<KeyHint> hints,
               int right) noexcept
{
    // The same text size for the whole line: the largest in which all of it fits.
    int keys = 0, cells = 0;
    for (const auto &hint : hints)
    {
        const int shapes = hint.key == "Triangle" || hint.key == "Circle" || hint.key == "Cross" ||
                           hint.key == "Square" || hint.key == "D-pad";
        keys += 38 + (hint.key.empty() ? 0
                      : shapes         ? static_cast<int>(key_height)
                                       : static_cast<int>(width_of(hint.key, 2)) + 18);
        cells += static_cast<int>(i18n::cells(hint.label));
    }
    const unsigned style = keys + cells * 12 <= right - x ? 4 : 2;
    for (const auto &hint : hints)
    {
        const int label = static_cast<int>(width_of(hint.label, style));
        if (x + 60 + label > right)
            return;
        if (!hint.key.empty())
            x += keycap(c, x, y, hint.key) + 10;
        c.text(to_unsigned(x), middle(y, static_cast<int>(key_height), style), hint.label, style,
               muted);
        x += label + 28;
    }
}
} // namespace term::style
