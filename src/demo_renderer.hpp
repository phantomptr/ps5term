/*
 * ps5-native-app-boilerplate - Small CPU-rendered demonstration API.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Keeps PS5 VideoOut setup and the bitmap font out of the starter main file.
 */

#pragma once
#include "i18n.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ps5::demo
{
enum class Color : std::uint32_t
{
    background = UINT32_C(0xff190d0a),
    panel = UINT32_C(0xff301f17),
    white = UINT32_C(0xffffffff),
    cyan = UINT32_C(0xffffff00),
    magenta = UINT32_C(0xffff00ff),
    yellow = UINT32_C(0xff00ffff),
};

class Canvas;
using DrawScene = void (*)(Canvas &) noexcept;
[[noreturn]] void run(DrawScene draw, std::string_view ready_message) noexcept;

class Canvas final
{
  public:
    void clear(Color color) noexcept;
    void rectangle(unsigned x, unsigned y, unsigned width, unsigned height, Color color) noexcept;
    // The whole width, from one colour at the top to another at the bottom.
    void gradient(unsigned y, unsigned height, Color top, Color bottom) noexcept;
    // Smooth-edged shapes; a corner's radius is at most 24.
    void rounded(unsigned x, unsigned y, unsigned width, unsigned height, unsigned radius,
                 Color color) noexcept;
    void outline(unsigned x, unsigned y, unsigned width, unsigned height, unsigned radius,
                 unsigned thickness, Color color) noexcept;
    // Light (or, in a dark colour, a shadow) around a rounded rectangle, fading over `spread`
    // pixels (at most 40). Draw it before the rectangle itself.
    void glow(unsigned x, unsigned y, unsigned width, unsigned height, unsigned radius,
              unsigned spread, Color color, unsigned strength) noexcept;
    // Everything drawn so far, `alpha` of 256 of the way to `color`.
    void shade(Color color, unsigned alpha) noexcept;
    // A soft oval light, `strength` of 255 in its middle and nothing at its edge.
    void light(int center_x, int center_y, int radius_x, int radius_y, Color color,
               unsigned strength) noexcept;
    // The whole picture, out to memory of `pixels` words and back.
    static constexpr std::size_t pixels = std::size_t{1920} * 1080;
    void take(std::uint32_t *copy) const noexcept;
    void put(const std::uint32_t *copy) noexcept;
    void circle(unsigned center_x, unsigned center_y, unsigned radius, Color color) noexcept;
    void ring(unsigned center_x, unsigned center_y, unsigned radius, unsigned thickness,
              Color color) noexcept;
    void line(int x0, int y0, int x1, int y1, unsigned thickness, Color color) noexcept;
    // Native-pixel styles: 1=12px, 2=16px, 3=24px, 4=20px (text_metrics.hpp).
    void text(unsigned x, unsigned y, std::string_view value, unsigned scale, Color color) noexcept;
    // One terminal cell (style 2) for any code point. Returns false when the atlas
    // has no glyph; the replacement character is drawn in that case.
    bool glyph(unsigned x, unsigned y, std::uint32_t code_point, Color color,
               unsigned style = 2) noexcept;

    // A character two cells wide (Chinese, Japanese, Korean), from assets/fonts/wide.bin.
    // False, with nothing drawn, when that font has no such character.
    bool wide_glyph(unsigned x, unsigned y, std::uint32_t code_point, Color color,
                    unsigned style = 2) noexcept;

    // A pre-rendered translation run; returns its drawn width in pixels.
    unsigned draw_run(unsigned x, unsigned y, const term::i18n::Run &run, unsigned style,
                      Color color) noexcept;

  public:
    explicit Canvas(std::uint32_t *pixels) noexcept : pixels_{pixels}
    {
    }

  private:
    std::uint32_t *pixels_;

    friend void run(DrawScene draw, std::string_view ready_message) noexcept;
};

// Sends frames to the screen's two buffers, only the 128x128 blocks that changed.
class Presenter
{
  public:
    static constexpr unsigned blocks = 15 * 9;
    // Notes what differs between two frames; both buffers are then due those blocks.
    void changed(const std::uint32_t *now, const std::uint32_t *before) noexcept;
    void all() noexcept;
    // Brings a buffer up to date; returns how many blocks that took.
    unsigned send(const std::uint32_t *frame, void *screen, unsigned buffer) noexcept;

  private:
    std::array<std::array<bool, blocks>, 2> waiting_{};
};

void read_asset_text(const char *path, std::span<char> destination,
                     std::string_view fallback) noexcept;
} // namespace ps5::demo
