/*
 * ps5-native-app-boilerplate - CPU VideoOut demonstration implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Provides the bounded drawing surface and PS5 presentation loop used by the
 * editable starter application.
 */

#include "demo_renderer.hpp"
#include "font_atlas.hpp"
#include "text_metrics.hpp"
#include "i18n.hpp"
#include "wide_font.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>

extern "C"
{
    std::size_t sceKernelGetDirectMemorySize();
    int sceKernelAllocateDirectMemory(std::int64_t search_start, std::int64_t search_end,
                                      std::size_t length, std::size_t alignment, int memory_type,
                                      std::int64_t *physical_address);
    int sceKernelMapDirectMemory(void **address, std::size_t length, int protection, int flags,
                                 std::int64_t physical_address, std::size_t alignment);
    int sceKernelMapNamedFlexibleMemory(void **address, std::size_t length, int protection,
                                        int flags, const char *name);
    int sceKernelSendNotificationRequest(std::uint32_t device, void *request, std::size_t size,
                                         int blocking);
    int sceKernelUsleep(std::uint32_t microseconds);
    int sceSystemServiceHideSplashScreen();
    int open(const char *path, int flags, ...);
    long read(int descriptor, void *buffer, std::size_t size);
    int close(int descriptor);
    int sceVideoOutOpen(std::int32_t user_id, std::int32_t bus_type, std::int32_t index,
                        const void *param);
    int sceVideoOutSetFlipRate(std::int32_t handle, std::int32_t rate);
    int sceVideoOutSubmitFlip(std::int32_t handle, std::int32_t buffer_index,
                              std::uint32_t flip_mode, std::int64_t flip_argument);
    int sceVideoOutWaitVblank(std::int32_t handle);
    bool ps5ObserveOwnedAllocation(const void *address) noexcept;
}

namespace ps5::demo
{
namespace
{
constexpr unsigned frame_width = 1920;
constexpr unsigned frame_height = 1080;
constexpr std::size_t frame_bytes = 0x1000000;
constexpr std::size_t memory_bytes = frame_bytes * 2;
constexpr std::size_t memory_alignment = 0x200000;
constexpr int memory_type_wc_garlic = 3;
constexpr int map_protection = 0x33;
constexpr std::uint64_t pixel_format_rgba8_srgb = UINT64_C(0x8000000022000000);

struct VideoBuffer
{
    void *data;
    void *metadata;
    void *reserved0;
    void *reserved1;
};

struct VideoAttribute
{
    std::uint8_t reserved[80];
};

extern "C" void sceVideoOutSetBufferAttribute2(VideoAttribute *attribute,
                                               std::uint64_t pixel_format,
                                               std::uint32_t tiling_mode, std::uint32_t width,
                                               std::uint32_t height, std::uint64_t option,
                                               std::uint32_t dcc_control,
                                               std::uint64_t dcc_clear_color);
extern "C" int sceVideoOutRegisterBuffers2(std::int32_t handle, std::int32_t set_index,
                                           std::int32_t buffer_index_start, VideoBuffer *buffers,
                                           std::int32_t buffer_count, VideoAttribute *attribute,
                                           std::int32_t category, void *option);

struct NotificationRequest
{
    std::uint8_t reserved[45];
    char message[3075];
};

class File final
{
  public:
    explicit File(int descriptor = -1) noexcept : descriptor_{descriptor}
    {
    }

    ~File()
    {
        reset();
    }

    File(const File &) = delete;
    File &operator=(const File &) = delete;

    File(File &&other) noexcept : descriptor_{std::exchange(other.descriptor_, -1)}
    {
    }

    File &operator=(File &&other) noexcept
    {
        if (this != &other)
        {
            reset();
            descriptor_ = std::exchange(other.descriptor_, -1);
        }
        return *this;
    }

    [[nodiscard]] bool valid() const noexcept
    {
        return descriptor_ >= 0;
    }

    [[nodiscard]] int get() const noexcept
    {
        return descriptor_;
    }

  private:
    void reset() noexcept
    {
        if (descriptor_ >= 0)
        {
            (void)close(descriptor_);
            descriptor_ = -1;
        }
    }

    int descriptor_;
};

class LifetimeProbe final
{
  public:
    explicit LifetimeProbe(bool &destroyed) noexcept : destroyed_{&destroyed}
    {
    }

    ~LifetimeProbe()
    {
        *destroyed_ = true;
    }

    LifetimeProbe(const LifetimeProbe &) = delete;
    LifetimeProbe &operator=(const LifetimeProbe &) = delete;

  private:
    bool *destroyed_;
};

NotificationRequest notification{};

void copy_message(std::span<char> destination, std::string_view source) noexcept
{
    if (destination.empty())
        return;

    const std::size_t count =
        source.size() < destination.size() - 1 ? source.size() : destination.size() - 1;
    for (std::size_t index = 0; index < count; ++index)
        destination[index] = source[index];
    destination[count] = '\0';
}

void notify(std::string_view message) noexcept
{
    copy_message(std::span{notification.message}, message);
    (void)sceKernelSendNotificationRequest(0, &notification, sizeof(notification), 0);
}

[[nodiscard]] bool verify_unique_ownership() noexcept
{
    bool destroyed = false;
    {
        std::unique_ptr<LifetimeProbe> probe{new (std::nothrow_t{}) LifetimeProbe{destroyed}};
        if (!ps5ObserveOwnedAllocation(probe.get()))
            return false;
    }
    return destroyed;
}

[[noreturn]] void halt(std::string_view message) noexcept
{
    notify(message);
    for (;;)
        (void)sceKernelUsleep(1000000);
}

// The scene is drawn in ordinary memory, row by row, and only what changed is sent to the
// screen's memory (Presenter below): that memory is slow to read and has its pixels in tiles.
constexpr std::size_t at(unsigned x, unsigned y) noexcept
{
    return static_cast<std::size_t>(y) * frame_width + x;
}
constexpr std::uint32_t mix(std::uint32_t from, std::uint32_t to, unsigned alpha) noexcept
{
    std::uint32_t out = 0xff000000U;
    for (unsigned shift = 0; shift < 24; shift += 8)
        out |=
            ((((from >> shift) & 255U) * (255U - alpha) + ((to >> shift) & 255U) * alpha + 127U) /
             255U)
            << shift;
    return out;
}
void blend_pixel(std::uint32_t *pixels, unsigned x, unsigned y, std::uint32_t color,
                 unsigned alpha) noexcept
{
    if (!alpha || x >= frame_width || y >= frame_height)
        return;
    auto &pixel = pixels[at(x, y)];
    pixel = alpha >= 255 ? color : mix(pixel, color, alpha);
}

void fill_rect(std::uint32_t *pixels, unsigned x, unsigned y, unsigned width, unsigned height,
               Color color) noexcept
{
    if (x >= frame_width || y >= frame_height)
        return;

    const unsigned right = width > frame_width - x ? frame_width : x + width;
    const unsigned bottom = height > frame_height - y ? frame_height : y + height;
    for (unsigned row = y; row < bottom; ++row)
        std::fill(pixels + at(x, row), pixels + at(right, row), static_cast<std::uint32_t>(color));
}

// How much of each pixel of a corner's square lies inside the curve (0..255), the square's
// outer corner first. Made once per radius: every card and button uses the same few.
constexpr unsigned max_radius = 24;
const std::uint8_t *corner(unsigned radius) noexcept
{
    static std::uint8_t table[max_radius + 1][max_radius * max_radius];
    static bool made[max_radius + 1];
    auto *cells = table[radius];
    if (made[radius])
        return cells;
    // In eighths of a pixel, at the middle of each of 8x8 parts.
    const int limit = static_cast<int>(radius) * 16;
    for (unsigned row = 0; row < radius; ++row)
        for (unsigned column = 0; column < radius; ++column)
        {
            unsigned inside = 0;
            for (int part = 0; part < 64; ++part)
            {
                const int dx = limit - static_cast<int>(column) * 16 - (part % 8) * 2 - 1,
                          dy = limit - static_cast<int>(row) * 16 - (part / 8) * 2 - 1;
                inside += dx * dx + dy * dy <= limit * limit;
            }
            cells[row * radius + column] = static_cast<std::uint8_t>(inside * 255U / 64U);
        }
    made[radius] = true;
    return cells;
}
// Coverage of a rounded rectangle at one of its pixels.
unsigned rounded_at(const std::uint8_t *cells, unsigned radius, unsigned width, unsigned height,
                    unsigned column, unsigned row) noexcept
{
    const unsigned across = std::min(column, width - 1 - column),
                   down = std::min(row, height - 1 - row);
    return across < radius && down < radius ? cells[down * radius + across] : 255U;
}

void draw_coverage(std::uint32_t *pixels, unsigned x, unsigned y, const std::uint8_t *coverage,
                   unsigned width, unsigned height, std::uint32_t foreground) noexcept;
const std::uint8_t *atlas_for(unsigned style) noexcept
{
    return style == 1   ? font::atlas1
           : style == 3 ? font::atlas3
           : style == 4 ? font::atlas4
                        : font::atlas2;
}
// The characters of font::extra_codes, drawn at this size too.
const std::uint8_t *extra_for(unsigned style) noexcept
{
    return style == 1   ? font::extra1
           : style == 3 ? font::extra3
           : style == 4 ? font::extra4
                        : font::extra2;
}
void draw_text(std::uint32_t *pixels, unsigned x, unsigned y, std::string_view value,
               unsigned scale, Color color) noexcept
{
    const unsigned width = term::text_metrics::advance(scale);
    const unsigned height = term::text_metrics::height(scale);
    if (!width || x >= frame_width || y >= frame_height)
        return;
    const auto *atlas = atlas_for(scale);
    const auto foreground = static_cast<std::uint32_t>(color);
    for (const char character : value)
    {
        const auto code = static_cast<unsigned char>(character);
        const unsigned glyph = (code >= 32 && code <= 126 ? code : '?') - 32;
        draw_coverage(pixels, x, y, atlas + glyph * width * height, width, height, foreground);
        x += width;
        if (x >= frame_width)
            return;
    }
}
void draw_coverage(std::uint32_t *pixels, unsigned x, unsigned y, const std::uint8_t *coverage,
                   unsigned width, unsigned height, std::uint32_t foreground) noexcept
{
    if (x >= frame_width || y >= frame_height)
        return;
    const unsigned columns = std::min(width, frame_width - x),
                   rows = std::min(height, frame_height - y);
    for (unsigned row = 0; row < rows; ++row)
    {
        auto *pixel = pixels + at(x, y + row);
        const auto *alpha = coverage + static_cast<std::size_t>(row) * width;
        for (unsigned column = 0; column < columns; ++column)
            if (alpha[column])
                pixel[column] = mix(pixel[column], foreground, alpha[column]);
    }
}

void flush_range(void *address, std::size_t length) noexcept
{
#if defined(__x86_64__)
    auto *at = static_cast<std::uint8_t *>(address);
    const auto *end = at + length;

    for (; at < end; at += 64)
        __asm__ volatile("clflush (%0)" : : "r"(at) : "memory");
    __asm__ volatile("mfence" ::: "memory");
#else
    (void)address;
    (void)length;
#endif
}
} // namespace

void Canvas::clear(Color color) noexcept
{
    fill_rect(pixels_, 0, 0, frame_width, frame_height, color);
}

void Canvas::rectangle(unsigned x, unsigned y, unsigned width, unsigned height,
                       Color color) noexcept
{
    fill_rect(pixels_, x, y, width, height, color);
}

void Canvas::gradient(unsigned y, unsigned height, Color top, Color bottom) noexcept
{
    for (unsigned row = 0; row < height && y + row < frame_height; ++row)
        fill_rect(pixels_, 0, y + row, frame_width, 1,
                  static_cast<Color>(mix(static_cast<std::uint32_t>(top),
                                         static_cast<std::uint32_t>(bottom), row * 255 / height)));
}

void Canvas::rounded(unsigned x, unsigned y, unsigned width, unsigned height, unsigned radius,
                     Color color) noexcept
{
    radius = std::min({radius, max_radius, width / 2, height / 2});
    if (x >= frame_width || y >= frame_height || !width || !height)
        return;
    fill_rect(pixels_, x, y + radius, width, height - 2 * radius, color);
    if (!radius)
        return;
    fill_rect(pixels_, x + radius, y, width - 2 * radius, radius, color);
    fill_rect(pixels_, x + radius, y + height - radius, width - 2 * radius, radius, color);
    const auto *cells = corner(radius);
    const auto ink = static_cast<std::uint32_t>(color);
    for (unsigned row = 0; row < radius; ++row)
        for (unsigned column = 0; column < radius; ++column)
        {
            const unsigned alpha = cells[row * radius + column];
            const unsigned right = x + width - 1 - column, low = y + height - 1 - row;
            blend_pixel(pixels_, x + column, y + row, ink, alpha);
            blend_pixel(pixels_, right, y + row, ink, alpha);
            blend_pixel(pixels_, x + column, low, ink, alpha);
            blend_pixel(pixels_, right, low, ink, alpha);
        }
}

void Canvas::outline(unsigned x, unsigned y, unsigned width, unsigned height, unsigned radius,
                     unsigned thickness, Color color) noexcept
{
    radius = std::min({radius, max_radius, width / 2, height / 2});
    if (width <= 2 * thickness || height <= 2 * thickness)
        return;
    const unsigned inner = radius > thickness ? radius - thickness : 0,
                   band = std::max(radius, thickness), inside_width = width - 2 * thickness,
                   inside_height = height - 2 * thickness;
    const auto *outer_cells = corner(radius), *inner_cells = corner(inner);
    const auto ink = static_cast<std::uint32_t>(color);
    const auto draw = [&](unsigned column, unsigned row)
    {
        unsigned alpha = rounded_at(outer_cells, radius, width, height, column, row);
        if (column >= thickness && row >= thickness && column < width - thickness &&
            row < height - thickness)
            alpha -= std::min(alpha, rounded_at(inner_cells, inner, inside_width, inside_height,
                                                column - thickness, row - thickness));
        blend_pixel(pixels_, x + column, y + row, ink, alpha);
    };
    for (unsigned row = 0; row < height; ++row)
        if (row < band || row >= height - band)
            for (unsigned column = 0; column < width; ++column)
                draw(column, row);
        else
            for (unsigned column = 0; column < thickness; ++column)
            {
                draw(column, row);
                draw(width - 1 - column, row);
            }
}

void Canvas::glow(unsigned x, unsigned y, unsigned width, unsigned height, unsigned radius,
                  unsigned spread, Color color, unsigned strength) noexcept
{
    spread = std::min(spread, 40U);
    if (!spread || !width || !height)
        return;
    // Strength by squared distance from the rectangle's straight core.
    static std::uint8_t fade[(40 + max_radius) * (40 + max_radius) + 1];
    radius = std::min({radius, max_radius, width / 2, height / 2});
    const unsigned reach = spread + radius;
    for (unsigned distance = 0, square = 0; square <= reach * reach; ++square)
    {
        while ((distance + 1) * (distance + 1) <= square)
            ++distance;
        const unsigned out = distance > radius ? distance - radius : 0, left = spread - out;
        fade[square] = static_cast<std::uint8_t>(strength * left * left / (spread * spread));
    }
    const int x0 = static_cast<int>(x + radius), x1 = static_cast<int>(x + width - radius) - 1,
              y0 = static_cast<int>(y + radius), y1 = static_cast<int>(y + height - radius) - 1,
              margin = static_cast<int>(reach);
    const auto ink = static_cast<std::uint32_t>(color);
    for (int py = std::max(0, y0 - margin);
         py <= std::min(static_cast<int>(frame_height) - 1, y1 + margin); ++py)
    {
        const int dy = py < y0 ? y0 - py : py > y1 ? py - y1 : 0;
        const bool middle = dy <= static_cast<int>(radius);
        for (int px = std::max(0, x0 - margin);
             px <= std::min(static_cast<int>(frame_width) - 1, x1 + margin); ++px)
        {
            if (middle && px == x0) // Under the shape itself nothing shows.
                px = std::max(px, x1);
            const int dx = px < x0 ? x0 - px : px > x1 ? px - x1 : 0;
            const auto square = static_cast<unsigned>(dx * dx + dy * dy);
            if (square <= reach * reach)
                blend_pixel(pixels_, static_cast<unsigned>(px), static_cast<unsigned>(py), ink,
                            fade[square]);
        }
    }
}

void Canvas::shade(Color color, unsigned alpha) noexcept
{
    const auto ink = static_cast<std::uint32_t>(color);
    const std::uint32_t keep = 256 - std::min(alpha, 256U), add = 256 - keep;
    // Two channels at a time: every pixel of the screen goes through here.
    const std::uint32_t odd = ((ink >> 8) & 0x00ff00ffU) * add, even = (ink & 0x00ff00ffU) * add;
    for (std::size_t i = 0; i < at(0, frame_height); ++i)
    {
        const auto pixel = pixels_[i];
        pixels_[i] = ((((pixel & 0x00ff00ffU) * keep + even) >> 8) & 0x00ff00ffU) |
                     ((((pixel >> 8) & 0x00ff00ffU) * keep + odd) & 0xff00ff00U) | 0xff000000U;
    }
}

void Canvas::line(int x0, int y0, int x1, int y1, unsigned thickness, Color color) noexcept
{
    // In eighths of a pixel; a pixel's share is how many of its 4x4 parts are near enough.
    const int half = static_cast<int>(thickness) * 4, pad = static_cast<int>(thickness) / 2 + 1;
    const int ax = x0 * 8, ay = y0 * 8, vx = (x1 - x0) * 8, vy = (y1 - y0) * 8;
    const long length = static_cast<long>(vx) * vx + static_cast<long>(vy) * vy;
    for (int y = std::min(y0, y1) - pad; y <= std::max(y0, y1) + pad; ++y)
        for (int x = std::min(x0, x1) - pad; x <= std::max(x0, x1) + pad; ++x)
        {
            unsigned inside = 0;
            for (int part = 0; part < 16; ++part)
            {
                const long px = x * 8 + (part % 4) * 2 - 3 - ax,
                           py = y * 8 + (part / 4) * 2 - 3 - ay;
                const long along = std::clamp(px * vx + py * vy, 0L, length);
                const long dx = length ? px * length - along * vx : px,
                           dy = length ? py * length - along * vy : py;
                const long reach = half * (length ? length : 1L);
                inside += dx * dx + dy * dy <= reach * reach;
            }
            if (x >= 0 && y >= 0)
                blend_pixel(pixels_, static_cast<unsigned>(x), static_cast<unsigned>(y),
                            static_cast<std::uint32_t>(color), inside * 255U / 16U);
        }
}

void Canvas::light(int center_x, int center_y, int radius_x, int radius_y, Color color,
                   unsigned strength) noexcept
{
    if (radius_x <= 0 || radius_y <= 0)
        return;
    const auto ink = static_cast<std::uint32_t>(color);
    for (int y = std::max(0, center_y - radius_y);
         y < std::min(static_cast<int>(frame_height), center_y + radius_y); ++y)
        for (int x = std::max(0, center_x - radius_x);
             x < std::min(static_cast<int>(frame_width), center_x + radius_x); ++x)
        {
            // In 4096ths of the way to the edge, squared.
            const long dx = (x - center_x) * 4096L / radius_x,
                       dy = (y - center_y) * 4096L / radius_y;
            const long left = 4096 - (dx * dx + dy * dy) / 4096;
            if (left > 0)
                blend_pixel(pixels_, static_cast<unsigned>(x), static_cast<unsigned>(y), ink,
                            static_cast<unsigned>(left * left / 4096 * strength / 4096));
        }
}
void Canvas::take(std::uint32_t *copy) const noexcept
{
    static_assert(pixels == std::size_t{frame_width} * frame_height);
    std::memcpy(copy, pixels_, pixels * sizeof *copy);
}
void Canvas::put(const std::uint32_t *copy) noexcept
{
    std::memcpy(pixels_, copy, pixels * sizeof *copy);
}
void Canvas::circle(unsigned center_x, unsigned center_y, unsigned radius, Color color) noexcept
{
    ring(center_x, center_y, radius, radius, color);
}

void Canvas::ring(unsigned center_x, unsigned center_y, unsigned radius, unsigned thickness,
                  Color color) noexcept
{
    const int outer = static_cast<int>(radius) * 8, inner = outer - static_cast<int>(thickness) * 8,
              reach = static_cast<int>(radius) + 1;
    for (int y = -reach; y <= reach; ++y)
        for (int x = -reach; x <= reach; ++x)
        {
            unsigned inside = 0;
            for (int part = 0; part < 16; ++part)
            {
                const int px = x * 8 + (part % 4) * 2 - 3, py = y * 8 + (part / 4) * 2 - 3;
                const int square = px * px + py * py;
                inside += square <= outer * outer && (inner <= 0 || square >= inner * inner);
            }
            const int left = static_cast<int>(center_x) + x, top = static_cast<int>(center_y) + y;
            if (left >= 0 && top >= 0)
                blend_pixel(pixels_, static_cast<unsigned>(left), static_cast<unsigned>(top),
                            static_cast<std::uint32_t>(color), inside * 255U / 16U);
        }
}

namespace
{
bool rtl_marker_at(std::string_view text, std::size_t at)
{
    return at + term::i18n::rtl_marker_size <= text.size() &&
           static_cast<unsigned char>(text[at]) == 0xEE &&
           static_cast<unsigned char>(text[at + 1]) == 0x80 &&
           static_cast<unsigned char>(text[at + 2]) == 0x81;
}
// Pixel width of text as Canvas::text draws it.
unsigned text_pixels(std::string_view text, unsigned scale)
{
    const unsigned advance = term::text_metrics::advance(scale);
    unsigned total = 0;
    for (std::size_t i = 0; i < text.size();)
    {
        if (term::i18n::Run run; term::i18n::run_at(text, i, run))
        {
            total += std::max(1U, (run.width * advance + 5) / 10);
            i += term::i18n::run_marker_size;
        }
        else if (rtl_marker_at(text, i))
            i += term::i18n::rtl_marker_size;
        else
        {
            total += (static_cast<unsigned char>(text[i]) & 0xC0U) != 0x80U ? advance : 0;
            ++i;
        }
    }
    return total;
}
} // namespace

void Canvas::text(unsigned x, unsigned y, std::string_view value, unsigned scale,
                  Color color) noexcept
{
    // A right-to-left translation is stored in reading order (so printf arguments line up):
    // its pieces, rendered runs and plain text such as paths or numbers, are drawn in reverse.
    if (rtl_marker_at(value, 0))
    {
        std::string_view pieces[64];
        std::size_t count = 0, start = term::i18n::rtl_marker_size;
        for (std::size_t i = start; i <= value.size() && count < std::size(pieces);)
        {
            term::i18n::Run run;
            const bool at_run = i < value.size() && term::i18n::run_at(value, i, run);
            const bool at_marker = i < value.size() && rtl_marker_at(value, i);
            if (i == value.size() || at_run || at_marker)
            {
                if (i > start)
                    pieces[count++] = value.substr(start, i - start);
                if (at_run && count < std::size(pieces))
                    pieces[count++] = value.substr(i, term::i18n::run_marker_size);
                if (i == value.size())
                    break;
                i += at_run ? term::i18n::run_marker_size : term::i18n::rtl_marker_size;
                start = i;
                continue;
            }
            ++i;
        }
        for (std::size_t k = count; k-- > 0;)
        {
            const auto piece = pieces[k];
            // Brackets alone between pieces face the other way in right-to-left reading.
            char mirrored[8];
            if (piece.size() < sizeof mirrored &&
                piece.find_first_not_of(" ()[]{}<>") == std::string_view::npos)
            {
                for (std::size_t c = 0; c < piece.size(); ++c)
                {
                    const char ch = piece[piece.size() - 1 - c];
                    mirrored[c] = ch == '('   ? ')'
                                  : ch == ')' ? '('
                                  : ch == '[' ? ']'
                                  : ch == ']' ? '['
                                  : ch == '{' ? '}'
                                  : ch == '}' ? '{'
                                  : ch == '<' ? '>'
                                  : ch == '>' ? '<'
                                              : ch;
                }
                text(x, y, std::string_view(mirrored, piece.size()), scale, color);
            }
            else
                text(x, y, piece, scale, color);
            x += text_pixels(piece, scale);
            if (x >= frame_width)
                return;
        }
        return;
    }
    // ASCII runs use the native atlases; other UTF-8 characters (translations: accented Latin,
    // Cyrillic) come from the Unicode atlas, one cell each.
    const unsigned width = term::text_metrics::advance(scale);
    std::size_t i = 0;
    while (i < value.size() && x < frame_width)
    {
        std::size_t run = i;
        while (run < value.size() && static_cast<unsigned char>(value[run]) < 0x80)
            ++run;
        if (run > i)
        {
            draw_text(pixels_, x, y, value.substr(i, run - i), scale, color);
            x += static_cast<unsigned>(run - i) * width;
            i = run;
            continue;
        }
        if (term::i18n::Run run; term::i18n::run_at(value, i, run))
        {
            x += draw_run(x, y, run, scale, color);
            i += term::i18n::run_marker_size;
            continue;
        }
        if (rtl_marker_at(value, i)) // inside an argument: nothing to draw
        {
            i += term::i18n::rtl_marker_size;
            continue;
        }
        const auto lead = static_cast<unsigned char>(value[i]);
        std::size_t length = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        std::uint32_t code = lead & (length == 4 ? 0x07U : length == 3 ? 0x0FU : 0x1FU);
        for (std::size_t k = 1; k < length; ++k)
        {
            const auto next = i + k < value.size() ? static_cast<unsigned char>(value[i + k]) : 0;
            if ((next & 0xC0U) != 0x80U)
            {
                length = k; // Malformed: draw the replacement mark for what we have.
                code = 0xFFFD;
                break;
            }
            code = (code << 6) | (next & 0x3FU);
        }
        if (length == 1)
            code = 0xFFFD;
        glyph(x, y, code, color, scale);
        x += width;
        i += length;
    }
}

// A pre-rendered translation (see i18n.hpp): unpack its 4-bit coverage, scale it from the
// normal size to this text size (area average), and draw it with its baseline on the cell's.
unsigned Canvas::draw_run(unsigned x, unsigned y, const term::i18n::Run &run, unsigned style,
                          Color color) noexcept
{
    constexpr std::size_t source_limit = 2048 * 32, target_limit = 3072 * 48;
    static std::uint8_t source[source_limit], target[target_limit];
    const unsigned sw = run.width, sh = run.height;
    if (!sw || !sh || static_cast<std::size_t>(sw) * sh > source_limit)
        return 0;
    std::size_t filled = 0;
    for (std::size_t k = 0; k < run.size && filled < static_cast<std::size_t>(sw) * sh; ++k)
    {
        const std::uint8_t level = static_cast<std::uint8_t>((run.data[k] >> 4) * 17);
        for (unsigned repeat = (run.data[k] & 15U) + 1; repeat && filled < source_limit; --repeat)
            source[filled++] = level;
    }
    std::fill(source + filled, source + static_cast<std::size_t>(sw) * sh, std::uint8_t{0});
    const unsigned advance = term::text_metrics::advance(style),
                   cell_height = term::text_metrics::height(style);
    const unsigned tw = std::max(1U, (sw * advance + 5) / 10),
                   th = std::max(1U, (sh * cell_height + 10) / 20);
    if (static_cast<std::size_t>(tw) * th > target_limit)
        return tw;
    if (tw == sw && th == sh)
        std::copy(source, source + static_cast<std::size_t>(sw) * sh, target);
    else
        for (unsigned row = 0; row < th; ++row)
            for (unsigned col = 0; col < tw; ++col)
            {
                const unsigned x0 = col * sw, x1 = (col + 1) * sw, y0 = row * sh,
                               y1 = (row + 1) * sh;
                unsigned sum = 0, area = 0;
                for (unsigned sy = y0 / th; sy * th < y1 && sy < sh; ++sy)
                    for (unsigned sx = x0 / tw; sx * tw < x1 && sx < sw; ++sx)
                    {
                        const unsigned ox = std::min(x1, (sx + 1) * tw) - std::max(x0, sx * tw),
                                       oy = std::min(y1, (sy + 1) * th) - std::max(y0, sy * th);
                        sum += source[sy * sw + sx] * ox * oy;
                        area += ox * oy;
                    }
                target[row * tw + col] =
                    static_cast<std::uint8_t>(area ? (sum + area / 2) / area : 0);
            }
    // The run's baseline sits 16/20 down the cell; rows above the cell start higher.
    const unsigned above = ((run.baseline > 16 ? run.baseline - 16 : 0) * cell_height + 10) / 20;
    if (y >= above && x < frame_width)
        draw_coverage(pixels_, x, y - above, target, tw, th, static_cast<std::uint32_t>(color));
    return tw;
}

// A wide (two-cell) character from the wide font file: 20x20 at the normal size, an area
// average of that at the others.
bool Canvas::wide_glyph(unsigned x, unsigned y, std::uint32_t code_point, Color color,
                        unsigned style) noexcept
{
    if (x >= frame_width || y >= frame_height)
        return false;
    const auto *packed = term::wide_font::glyph(code_point);
    if (!packed)
        return false;
    constexpr unsigned side = term::wide_font::cell;
    std::uint8_t source[side * side];
    for (unsigned i = 0; i < side * side; ++i)
    {
        const unsigned level = (i & 1U) ? packed[i / 2] & 15U : packed[i / 2] >> 4;
        source[i] = static_cast<std::uint8_t>(level * 17U);
    }
    const unsigned width = term::text_metrics::advance(style) * 2,
                   height = term::text_metrics::height(style);
    const auto foreground = static_cast<std::uint32_t>(color);
    if (width == side && height == side)
    {
        draw_coverage(pixels_, x, y, source, side, side, foreground);
        return true;
    }
    std::uint8_t coverage[30 * 30];
    if (width > 30 || height > 30)
        return false;
    for (unsigned row = 0; row < height; ++row)
        for (unsigned col = 0; col < width; ++col)
        {
            // Source rectangle in 1/(width*height) units of the 20x20 glyph.
            const unsigned x0 = col * side, x1 = (col + 1) * side, y0 = row * side,
                           y1 = (row + 1) * side;
            unsigned sum = 0, area = 0;
            for (unsigned sy = y0 / height; sy * height < y1 && sy < side; ++sy)
                for (unsigned sx = x0 / width; sx * width < x1 && sx < side; ++sx)
                {
                    const unsigned ox = std::min(x1, (sx + 1) * width) - std::max(x0, sx * width),
                                   oy = std::min(y1, (sy + 1) * height) - std::max(y0, sy * height);
                    sum += source[sy * side + sx] * ox * oy;
                    area += ox * oy;
                }
            coverage[row * width + col] =
                static_cast<std::uint8_t>(area ? (sum + area / 2) / area : 0);
        }
    draw_coverage(pixels_, x, y, coverage, width, height, foreground);
    return true;
}

bool Canvas::glyph(unsigned x, unsigned y, std::uint32_t code_point, Color color,
                   unsigned style) noexcept
{
    if (x >= frame_width || y >= frame_height)
        return false;
    const unsigned width = term::text_metrics::advance(style),
                   height = term::text_metrics::height(style);
    if (!width || !height)
        return false;
    const auto foreground = static_cast<std::uint32_t>(color);
    if (code_point >= 32 && code_point <= 126)
    {
        draw_coverage(pixels_, x, y, atlas_for(style) + (code_point - 32) * width * height, width,
                      height, foreground);
        return true;
    }
    const auto *first = std::begin(font::extra_codes), *last = std::end(font::extra_codes);
    const auto find = [&](std::uint32_t code)
    {
        const auto *at = std::lower_bound(first, last, code);
        return at != last && *at == code ? at : nullptr;
    };
    const auto *at = find(code_point);
    const bool known = at != nullptr;
    if (!at)
        at = find(0xFFFD);
    if (at)
    {
        const auto *source =
            extra_for(style) + static_cast<std::size_t>(at - first) * width * height;
        draw_coverage(pixels_, x, y, source, width, height, foreground);
    }
    return known;
}

void read_asset_text(const char *path, std::span<char> destination,
                     std::string_view fallback) noexcept
{
    copy_message(destination, fallback);
    File descriptor{open(path, 0)};
    if (!descriptor.valid() || destination.empty())
        return;

    const long count = read(descriptor.get(), destination.data(), destination.size() - 1);
    if (count <= 0)
        return;

    std::size_t length = static_cast<std::size_t>(count);
    while (length > 0 && (destination[length - 1] == '\r' || destination[length - 1] == '\n'))
        --length;
    destination[length] = '\0';
}

namespace
{
// The screen's memory is 64 KiB blocks of 128x128 pixels, 15 across. Inside a block the pixels
// are in 16-byte groups of 4 side by side, in this order.
constexpr unsigned block_side = 128, blocks_across = frame_width / block_side,
                   blocks_down = (frame_height + block_side - 1) / block_side,
                   groups = block_side * block_side / 4;
constexpr std::size_t block_bytes = 0x10000;
constexpr unsigned tiled_offset(unsigned x, unsigned y) noexcept
{
    return ((y << 4) & 0x70U) ^ ((y << 5) & 0xf00U) ^ ((y << 9) & 0x1000U) ^ ((y << 8) & 0x4000U) ^
           ((x << 2) & 0xcU) ^ ((x << 5) & 0x380U) ^ ((x << 4) & 0x400U) ^ ((x << 6) & 0x800U) ^
           ((x << 9) & 0xa000U);
}
} // namespace

void Presenter::changed(const std::uint32_t *now, const std::uint32_t *before) noexcept
{
    // Both frames in the order they lie in memory, a block's width of a row at a time. (Not
    // memcmp: the console's goes byte by byte.)
    for (unsigned y = 0; y < blocks_down * block_side; ++y)
        for (unsigned x = 0; x < blocks_across; ++x)
        {
            const auto *a = now + at(x * block_side, y), *b = before + at(x * block_side, y);
            std::uint32_t different = 0;
            for (unsigned i = 0; i < block_side; ++i)
                different |= a[i] ^ b[i];
            if (different)
                waiting_[0][y / block_side * blocks_across + x] =
                    waiting_[1][y / block_side * blocks_across + x] = true;
        }
}

void Presenter::all() noexcept
{
    for (auto &buffer : waiting_)
        buffer.fill(true);
}

unsigned Presenter::send(const std::uint32_t *frame, void *screen, unsigned buffer) noexcept
{
    static std::uint32_t order[groups];
    if (!order[1])
        for (unsigned y = 0; y < block_side; ++y)
            for (unsigned x = 0; x < block_side; x += 4)
                order[tiled_offset(x, y) / 16] = static_cast<std::uint32_t>(at(x, y));
    unsigned sent = 0;
    for (unsigned block = 0; block < blocks; ++block)
    {
        if (!std::exchange(waiting_[buffer][block], false))
            continue;
        const auto *from =
            frame + at(block % blocks_across * block_side, block / blocks_across * block_side);
        auto *to = static_cast<std::uint8_t *>(screen) + block * block_bytes;
        for (unsigned group = 0; group < groups; ++group)
            std::memcpy(to + static_cast<std::size_t>(group) * 16, from + order[group], 16);
        flush_range(to, block_bytes);
        ++sent;
    }
    return sent;
}

[[noreturn]] void run(DrawScene draw, std::string_view ready_message) noexcept
{
    if (!verify_unique_ownership())
        halt("PS5Term: unique ownership failed");
    if (draw == nullptr)
        halt("PS5Term: scene callback missing");

    (void)sceSystemServiceHideSplashScreen();
    const int video = sceVideoOutOpen(0xff, 0, 0, nullptr);
    if (video < 0)
        halt("PS5Term: sceVideoOutOpen failed");

    const std::size_t pool_size = sceKernelGetDirectMemorySize();
    if (pool_size < memory_bytes)
        halt("PS5Term: insufficient direct memory");

    std::int64_t physical_address = 0;
    int result =
        sceKernelAllocateDirectMemory(0, static_cast<std::int64_t>(pool_size), memory_bytes,
                                      memory_alignment, memory_type_wc_garlic, &physical_address);
    if (result < 0)
        halt("PS5Term: direct-memory allocation failed");

    void *mapped = nullptr;
    result = sceKernelMapDirectMemory(&mapped, memory_bytes, map_protection, 0, physical_address,
                                      memory_alignment);
    if (result < 0)
        halt("PS5Term: direct-memory mapping failed");

    void *const screens[] = {mapped, static_cast<std::uint8_t *>(mapped) + frame_bytes};
    // The frame being drawn and the one before it, with whole blocks at the bottom edge.
    constexpr std::size_t scene_bytes = at(0, blocks_down * block_side) * sizeof(std::uint32_t);
    // Not mmap: its raw system call ends an app here (tools/build.sh checks for those).
    void *scenes = nullptr;
    if (sceKernelMapNamedFlexibleMemory(&scenes, scene_bytes * 2, 3, 0, "PS5TermScreen") != 0)
        halt("PS5Term: insufficient memory");
    auto *now = static_cast<std::uint32_t *>(scenes);
    auto *before = now + scene_bytes / sizeof(std::uint32_t);
    static Presenter presenter;
    presenter.all();
    {
        Canvas canvas{now};
        draw(canvas);
    }
    (void)presenter.send(now, screens[0], 0);
    (void)presenter.send(now, screens[1], 1);
    std::swap(now, before);

    std::array<VideoBuffer, 2> buffers{{
        {screens[0], nullptr, nullptr, nullptr},
        {screens[1], nullptr, nullptr, nullptr},
    }};
    VideoAttribute attribute{};
    (void)sceVideoOutSetFlipRate(video, 0);
    sceVideoOutSetBufferAttribute2(&attribute, pixel_format_rgba8_srgb, 0, frame_width,
                                   frame_height, 0, 0, 0);

    result = sceVideoOutRegisterBuffers2(video, 0, 0, buffers.data(),
                                         static_cast<std::int32_t>(buffers.size()), &attribute, 0,
                                         nullptr);
    if (result < 0)
        halt("PS5Term: buffer registration failed");
    if (sceVideoOutSubmitFlip(video, 0, 1, 1) < 0)
        halt("PS5Term: initial flip failed");

    (void)sceVideoOutWaitVblank(video);
    notify(ready_message);

    // Returning from main or calling exit crashes this launch context.
    // A frame that looks like the one before is not sent again, apart from one now and then.
    constexpr unsigned longest_rest = 30;
    unsigned buffer = 1, rested = 0;
    std::int64_t flips = 1;
    for (;;)
    {
        Canvas canvas{now};
        draw(canvas);
        presenter.changed(now, before);
        if (presenter.send(now, screens[buffer], buffer) || ++rested >= longest_rest)
        {
            (void)sceVideoOutSubmitFlip(video, static_cast<int>(buffer), 1, ++flips);
            buffer ^= 1U;
            rested = 0;
        }
        std::swap(now, before);
        (void)sceVideoOutWaitVblank(video);
    }
}
} // namespace ps5::demo
