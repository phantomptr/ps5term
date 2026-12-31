// PS5Term - the Thank you page. GPL-3.0-or-later
//
// A heart of stars, one for everyone who gave something to PhantomPtr's projects. Their names
// light up in its middle one after the other, and all of them stand below. Same size, same light:
// nothing tells who gave more. The heart is the one on the projects' websites
// (site/thanks/starHeart.js); scripts/supporters.mjs makes supporters.inc from it.
#include "app.hpp"
#include "app_style.hpp"
#include "text_metrics.hpp"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <new>
namespace term
{
using namespace style;
namespace
{
struct SupporterStar
{
    short x, y;
    unsigned char tone;
};
#include "supporters.inc"
constexpr int name_count = static_cast<int>(std::size(supporter_names)),
              star_count = static_cast<int>(std::size(supporter_stars));
static_assert(name_count <= App::thanks_most && star_count >= name_count && star_count < 256);

// The same night in every theme: it is a picture.
constexpr Color night = rgb(20, 10, 34), dusk = rgb(39, 16, 49), plum = rgb(69, 22, 63),
                rose = rgb(255, 79, 123), gold = rgb(255, 180, 94), lilac = rgb(195, 166, 255),
                starlight = rgb(255, 240, 223), white = rgb(255, 255, 255);
constexpr Color tones[] = {lilac, rose, gold};
constexpr Color name_colors[] = {starlight, rgb(255, 195, 210), rgb(255, 217, 168)};
constexpr int middle_x = 960, middle_y = 366, heart_scale = 17; // the heart: 32 units wide
constexpr int names_top = 688, names_bottom = 936, names_width = 1720;
constexpr std::uint64_t first_name = 3200000, each_name = 2600000, gather = 1500000,
                        fade_in = 450000;

// The same "random" number for the same star, 0..255.
constexpr unsigned chance(int i, unsigned salt) noexcept
{
    std::uint32_t h = (static_cast<std::uint32_t>(i) + 1) * 2654435761U ^ salt * 2246822519U;
    h ^= h >> 15;
    h *= 3266489917U;
    return (h ^ h >> 13) & 255U;
}
int width_of(std::string_view value, unsigned size) noexcept
{
    return static_cast<int>(i18n::cells(value) * text_metrics::advance(size));
}
void centered(ps5::demo::Canvas &c, int y, std::string_view value, unsigned size,
              Color color) noexcept
{
    c.text(to_unsigned(middle_x - width_of(value, size) / 2), to_unsigned(y), value, size, color);
}
void draw_sky(ps5::demo::Canvas &c) noexcept
{
    c.gradient(0, 600, night, dusk);
    c.gradient(600, 480, dusk, plum);
    c.light(middle_x, middle_y, 820, 430, rose, 62);
    c.light(middle_x, 1080, 1000, 420, gold, 40);
    for (int i = 0; i < 150; ++i)
    {
        const auto x = (chance(i, 6) * 256 + chance(i, 7)) * 1900 / 65536 + 10,
                   y = (chance(i, 8) * 256 + chance(i, 9)) * 640 / 65536 + 10;
        c.rectangle(x, y, 1 + chance(i, 10) / 200, 1 + chance(i, 10) / 200,
                    blend(dusk, lilac, 60 + chance(i, 11) / 2));
    }
    for (const auto &link : supporter_links)
    {
        const auto &a = supporter_stars[link[0]], &b = supporter_stars[link[1]];
        c.line(middle_x + a.x * heart_scale / 100, middle_y + a.y * heart_scale / 100,
               middle_x + b.x * heart_scale / 100, middle_y + b.y * heart_scale / 100, 1,
               blend(dusk, lilac, 84));
    }
}
} // namespace

void App::open_thanks() noexcept
{
    thanks_open_ = true;
    thanks_since_ = now_;
    thanks_next_ = now_ + first_name;
    thanks_name_ = -1;
    // Every name in running text, each row in the middle; smaller only when there are many.
    for (const unsigned size : {2U, 1U})
    {
        thanks_size_ = size;
        const int cell = static_cast<int>(text_metrics::advance(size)), gap = 3 * cell,
                  height = static_cast<int>(text_metrics::height(size)) + 10;
        int y = names_top, x = 0, row = 0;
        const auto finish_row = [&](int end)
        {
            for (int i = row; i < end; ++i)
                thanks_places_[i].x += middle_x - (x - gap) / 2;
            row = end;
        };
        for (int i = 0; i < name_count; ++i)
        {
            const int width = static_cast<int>(text_metrics::length(supporter_names[i])) * cell;
            if (x && x + width > names_width)
            {
                finish_row(i);
                x = 0;
                y += height;
            }
            thanks_places_[i] = {x, y, width, height};
            x += width + gap;
        }
        finish_row(name_count);
        thanks_fit_ = y + height <= names_bottom;
        if (thanks_fit_)
            break;
    }
}
void App::close_thanks() noexcept
{
    thanks_open_ = false;
    thanks_sky_.reset();
}
void App::step_thanks(int direction) noexcept
{
    // Another start on every visit: nobody is always the last.
    thanks_name_ = thanks_name_ < 0 ? static_cast<int>(now_ / 1000 % name_count)
                                    : (thanks_name_ + direction + name_count) % name_count;
    thanks_lit_ = now_;
    thanks_next_ = now_ + 2 * each_name;
}
void App::draw_thanks(ps5::demo::Canvas &c) noexcept
{
    char line[200];
    // What never moves is drawn once and then copied. Without the memory for it: every time.
    if (thanks_sky_)
        c.put(thanks_sky_.get());
    else
    {
        draw_sky(c);
        c.text(84, 40, tr("Thank you"), 3, starlight);
        const auto family = tr("A gift supports every PhantomPtr project, not just one app. That's "
                               "why each of them thanks the same people.");
        centered(c, 642, family, fitting(family, 1760, 2), blend(plum, starlight, 200));
        for (int i = 0; i < name_count; ++i)
            c.text(to_unsigned(thanks_places_[i].x), to_unsigned(thanks_places_[i].y),
                   supporter_names[i], thanks_size_, name_colors[i % 3]);
        thanks_sky_.reset(new (std::nothrow) std::uint32_t[ps5::demo::Canvas::pixels]);
        if (thanks_sky_)
            c.take(thanks_sky_.get());
    }

    // The next name, unless the pointer rests on one.
    int pointed = -1;
    for (int i = 0; i < name_count && pointed < 0; ++i)
        if (hover(thanks_places_[i]))
            pointed = i;
    if (pointed >= 0)
    {
        if (pointed != thanks_name_)
            thanks_lit_ = now_;
        thanks_name_ = pointed;
        thanks_next_ = now_ + each_name;
    }
    else if (now_ >= thanks_next_)
    {
        step_thanks(1);
        thanks_next_ = now_ + each_name;
    }

    const auto passed = now_ - thanks_since_;
    for (int i = 0; i < star_count; ++i)
    {
        // Each comes in from further out, once; then it only twinkles.
        const std::uint64_t wait = chance(i, 1) * 2000ULL;
        if (passed <= wait)
            continue;
        const auto part = static_cast<int>(std::min(passed - wait, gather) * 1000 / gather);
        const int left = 1000 - part, away = left * left / 1000 * left / 1000;
        const auto &star = supporter_stars[i];
        const int home_x = middle_x + star.x * heart_scale / 100,
                  home_y = middle_y + star.y * heart_scale / 100;
        const int x = home_x + (star.x * heart_scale / 100 + static_cast<int>(chance(i, 2)) - 128) *
                                   away / 1000,
                  y = home_y + (star.y * heart_scale / 100 + static_cast<int>(chance(i, 3)) - 128) *
                                   away / 1000;
        if (x < 20 || y < 20 || x > 1900 || y > 1060)
            continue;
        const unsigned beat = 3000 + chance(i, 4) * 12;
        const auto at =
            static_cast<unsigned>((now_ / 1000 + chance(i, 5) * 40) % beat) * 512 / beat;
        const unsigned shine = 120 + (at < 256 ? at : 511 - at) * 90 / 255;
        const auto center_x = to_unsigned(x), center_y = to_unsigned(y);
        c.glow(center_x - 2, center_y - 2, 5, 5, 2, 15, tones[star.tone],
               shine * static_cast<unsigned>(part) / 1000);
        c.circle(center_x, center_y, 2, blend(tones[star.tone], white, 215));
    }

    const int heart_middle = middle_y - 26;
    if (thanks_name_ < 0)
    {
        i18n::format(line, sizeof line, trc("%u stars, one for each of you"),
                     static_cast<unsigned>(star_count));
        const auto shown =
            static_cast<unsigned>(std::min<std::uint64_t>(passed, 900000) * 255 / 900000);
        centered(c, heart_middle, line, fitting(line, 350), blend(dusk, starlight, shown));
        thanks_hints(c);
        return;
    }
    const auto lit = static_cast<unsigned>(std::min(now_ - thanks_lit_, fade_in) * 255 / fade_in);
    const auto &star = supporter_stars[thanks_name_];
    const int x = middle_x + star.x * heart_scale / 100, y = middle_y + star.y * heart_scale / 100;
    c.glow(to_unsigned(x - 3), to_unsigned(y - 3), 7, 7, 3, 40, gold, lit * 210 / 255);
    const int ray = 8 + static_cast<int>(lit) * 22 / 255;
    c.line(x - ray, y, x + ray, y, 1, starlight);
    c.line(x, y - ray, x, y + ray, 1, starlight);
    c.line(x - ray / 3, y, x + ray / 3, y, 3, white);
    c.line(x, y - ray / 3, x, y + ray / 3, 3, white);
    c.circle(to_unsigned(x), to_unsigned(y), 4, white);

    const auto name = supporter_names[thanks_name_];
    const auto &place = thanks_places_[thanks_name_];
    c.rounded(to_unsigned(place.x - 10), to_unsigned(place.y - 4), to_unsigned(place.w + 20),
              to_unsigned(place.h - 2), 12, blend(plum, rose, lit * 150 / 255));
    c.text(to_unsigned(place.x), to_unsigned(place.y), name, thanks_size_, white);

    // Its name in the middle: large in one line, or in as many as it takes.
    constexpr int room = 350;
    const auto ink = blend(rgb(74, 24, 62), white, lit);
    if (width_of(name, 3) <= room)
    {
        centered(c, heart_middle, name, 3, ink);
        thanks_hints(c);
        return;
    }
    const auto fits = static_cast<std::size_t>(room) / text_metrics::advance(4);
    std::string_view lines[6];
    int count = 0;
    for (auto rest = name; !rest.empty() && count < 6;)
    {
        std::size_t end = rest.size();
        while (text_metrics::length(rest.substr(0, end)) > fits)
        {
            const auto space = rest.rfind(' ', end - 1);
            if (space == std::string_view::npos || space == 0)
                break; // One long word: it may reach a little further.
            end = space;
        }
        lines[count++] = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    for (int i = 0; i < count; ++i)
        centered(c, heart_middle + 3 - (count - 1) * 15 + i * 30, lines[i], 4, ink);
    thanks_hints(c);
}
void App::thanks_hints(ps5::demo::Canvas &c) noexcept
{
    label_button(c, ui::help_back, tr("Back"), 4, text);
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 1018, {{"D-pad", tr("Choose")}, {"Circle", tr("Back")}});
    else if (last_input_ == InputKind::keyboard)
        key_hints(c, 84, 1018, {{"Esc", tr("Back")}});
}
} // namespace term
