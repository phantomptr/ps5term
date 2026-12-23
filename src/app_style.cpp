// PS5Term - the app's colours and themes. GPL-3.0-or-later
#include "app_style.hpp"
#include "i18n.hpp"
namespace term::style
{
namespace
{
// Numbers only (no pointers: see pointer.hpp on constant data). Order: background, panel,
// edge, text, muted text, accent, blue, selection, hover, red, amber; then the terminal's
// text colour and its 16 ANSI colours. ANSI black is never the background's colour: text in
// "black" must stay readable on the panel.
struct Theme
{
    unsigned char ui[11][3], foreground[3], ansi[16][3];
};
constexpr Theme themes[theme_count] = {
    // PS5Term
    {{{10, 15, 23},
      {17, 24, 35},
      {34, 47, 62},
      {212, 224, 237},
      {148, 168, 188},
      {89, 229, 206},
      {125, 175, 255},
      {38, 72, 112},
      {48, 64, 84},
      {255, 120, 137},
      {238, 205, 128}},
     {212, 224, 237},
     {{72, 72, 72},
      {224, 85, 97},
      {140, 194, 101},
      {209, 143, 82},
      {74, 165, 240},
      {193, 98, 222},
      {66, 179, 194},
      {215, 218, 224},
      {107, 114, 128},
      {255, 97, 110},
      {165, 224, 117},
      {240, 164, 93},
      {77, 196, 255},
      {222, 115, 255},
      {76, 209, 224},
      {240, 240, 240}}},
    // Dracula
    {{{24, 25, 33},
      {40, 42, 54},
      {68, 71, 90},
      {248, 248, 242},
      {166, 175, 212},
      {189, 147, 249},
      {139, 233, 253},
      {68, 71, 110},
      {58, 61, 80},
      {255, 85, 85},
      {241, 250, 140}},
     {248, 248, 242},
     {{98, 114, 164},
      {255, 85, 85},
      {80, 250, 123},
      {241, 250, 140},
      {189, 147, 249},
      {255, 121, 198},
      {139, 233, 253},
      {248, 248, 242},
      {130, 146, 196},
      {255, 110, 110},
      {105, 255, 148},
      {255, 255, 165},
      {214, 172, 255},
      {255, 146, 223},
      {164, 255, 255},
      {255, 255, 255}}},
    // Solarized Dark
    {{{0, 30, 38},
      {0, 43, 54},
      {30, 80, 94},
      {178, 190, 190},
      {134, 158, 164},
      {52, 190, 178},
      {38, 139, 210},
      {7, 74, 92},
      {10, 64, 80},
      {230, 80, 76},
      {215, 170, 40}},
     {178, 190, 190},
     {{60, 98, 108},
      {220, 50, 47},
      {133, 153, 0},
      {181, 137, 0},
      {38, 139, 210},
      {211, 54, 130},
      {42, 161, 152},
      {238, 232, 213},
      {88, 110, 117},
      {203, 75, 22},
      {150, 180, 60},
      {215, 170, 40},
      {90, 170, 230},
      {108, 113, 196},
      {80, 200, 190},
      {253, 246, 227}}},
    // Gruvbox Dark
    {{{29, 32, 33},
      {40, 40, 40},
      {80, 73, 69},
      {235, 219, 178},
      {184, 169, 148},
      {142, 192, 124},
      {131, 165, 152},
      {69, 90, 100},
      {60, 56, 54},
      {251, 73, 52},
      {250, 189, 47}},
     {235, 219, 178},
     {{102, 92, 84},
      {230, 70, 60},
      {170, 170, 50},
      {215, 153, 33},
      {90, 160, 165},
      {200, 120, 155},
      {120, 175, 125},
      {213, 196, 161},
      {146, 131, 116},
      {251, 73, 52},
      {184, 187, 38},
      {250, 189, 47},
      {131, 165, 152},
      {211, 134, 155},
      {142, 192, 124},
      {235, 219, 178}}},
    // High contrast
    {{{0, 0, 0},
      {16, 16, 16},
      {72, 72, 72},
      {255, 255, 255},
      {200, 200, 200},
      {255, 255, 0},
      {120, 200, 255},
      {0, 70, 160},
      {60, 60, 60},
      {255, 90, 90},
      {255, 200, 0}},
     {255, 255, 255},
     {{110, 110, 110},
      {255, 80, 80},
      {80, 255, 80},
      {255, 255, 80},
      {100, 170, 255},
      {255, 110, 255},
      {80, 255, 255},
      {255, 255, 255},
      {160, 160, 160},
      {255, 120, 120},
      {130, 255, 130},
      {255, 255, 130},
      {150, 200, 255},
      {255, 160, 255},
      {150, 255, 255},
      {255, 255, 255}}},
};
unsigned active = 0;
TerminalColors terminal{};
constexpr Color of(const unsigned char value[3]) noexcept
{
    return rgb(value[0], value[1], value[2]);
}
} // namespace
Color bg, surface, edge, text, muted, cyan, blue, selection_bg, hover_bg, red, amber;
Color palette[8];
Color raised, bg_top;
Color blend(Color from, Color to, unsigned alpha) noexcept
{
    const auto a = static_cast<std::uint32_t>(from), b = static_cast<std::uint32_t>(to);
    std::uint32_t out = 0xff000000U;
    for (unsigned shift = 0; shift < 24; shift += 8)
    {
        const unsigned x = (a >> shift) & 255, y = (b >> shift) & 255;
        out |= ((x * (255 - alpha) + y * alpha) / 255) << shift;
    }
    return static_cast<Color>(out);
}
std::string_view theme_name(unsigned theme) noexcept
{
    switch (theme)
    {
    case 1:
        return "Dracula";
    case 2:
        return "Solarized Dark";
    case 3:
        return "Gruvbox Dark";
    case 4:
        return N_("High contrast");
    default:
        return "PS5Term";
    }
}
unsigned current_theme() noexcept
{
    return active;
}
const TerminalColors &terminal_colors() noexcept
{
    return terminal;
}
void apply_theme(unsigned theme) noexcept
{
    active = theme < theme_count ? theme : 0;
    const auto &t = themes[active];
    bg = of(t.ui[0]);
    surface = of(t.ui[1]);
    edge = of(t.ui[2]);
    text = of(t.ui[3]);
    muted = of(t.ui[4]);
    cyan = of(t.ui[5]);
    blue = of(t.ui[6]);
    selection_bg = of(t.ui[7]);
    hover_bg = of(t.ui[8]);
    red = of(t.ui[9]);
    amber = of(t.ui[10]);
    raised = blend(surface, edge, 130);
    // High contrast stays plain black.
    bg_top = active == theme_count - 1 ? bg : blend(bg, cyan, 14);
    const Color colours[8] = {muted, red, cyan, amber, blue, rgb(199, 153, 245), cyan, text};
    for (unsigned i = 0; i < 8; ++i)
        palette[i] = colours[i];
    for (unsigned i = 0; i < 3; ++i)
        terminal.foreground[i] = t.foreground[i];
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned j = 0; j < 3; ++j)
            terminal.ansi[i][j] = t.ansi[i][j];
}
namespace
{
// The colours exist before anything draws, whatever order static objects start in.
const struct Startup
{
    Startup() noexcept
    {
        apply_theme(0);
    }
} startup;
} // namespace
} // namespace term::style
