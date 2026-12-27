/*
 * ps5-native-app-boilerplate - Host tests for reusable application behavior.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Validates bounded asset loading without requiring PS5 hardware.
 */

#include "demo_renderer.hpp"
#include "text_metrics.hpp"

#include <gtest/gtest.h>

#include <array>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <span>
#include <vector>

namespace
{
class AssetTextTest : public testing::Test
{
  protected:
    static constexpr const char *missing_path = "build/tests/missing-banner.txt";
    static constexpr const char *asset_path = "build/tests/banner.txt";

    void SetUp() override
    {
        (void)std::remove(missing_path);
        std::ofstream asset{asset_path, std::ios::binary};
        ASSERT_TRUE(asset.is_open());
        asset << "FROM APP0\r\n";
        ASSERT_TRUE(asset.good());
    }

    void TearDown() override
    {
        (void)std::remove(asset_path);
        (void)std::remove(missing_path);
    }
};

TEST_F(AssetTextTest, MissingAssetUsesFallback)
{
    std::array<char, 32> text{};
    ps5::demo::read_asset_text(missing_path, std::span{text}, "FALLBACK");
    EXPECT_STREQ(text.data(), "FALLBACK");
}

TEST_F(AssetTextTest, AssetTextTrimsLineEndings)
{
    std::array<char, 32> text{};
    ps5::demo::read_asset_text(asset_path, std::span{text}, "FALLBACK");
    EXPECT_STREQ(text.data(), "FROM APP0");
}

TEST_F(AssetTextTest, AssetTextRemainsNullTerminatedWhenTruncated)
{
    std::array<char, 5> bounded{};
    ps5::demo::read_asset_text(asset_path, std::span{bounded}, "FALLBACK");
    EXPECT_STREQ(bounded.data(), "FROM");
}

TEST(TerminalFont, AntialiasedGlyphAndClippedWrites)
{
    constexpr std::size_t words = 0x1000000 / sizeof(std::uint32_t);
    constexpr std::uint32_t background = 0xff000000, guard = 0x12345678;
    std::vector<std::uint32_t> buffer(words + 64, background);
    std::fill(buffer.begin() + words, buffer.end(), guard);
    ps5::demo::Canvas canvas(buffer.data());
    canvas.text(96, 226, "Wg", 2, ps5::demo::Color::white);
    bool partial = false, ink = false;
    for (std::size_t i = 0; i < words; ++i)
    {
        ink |= buffer[i] != background;
        partial |= buffer[i] != background && buffer[i] != 0xffffffff;
    }
    EXPECT_TRUE(ink);
    EXPECT_TRUE(partial);
    canvas.text(1919, 1079, "clipped", 3, ps5::demo::Color::white);
    canvas.text(0xffffffff, 0xffffffff, "outside", 2, ps5::demo::Color::white);
    for (std::size_t i = words; i < buffer.size(); ++i)
        EXPECT_EQ(buffer[i], guard);
}
TEST(TerminalFont, UnicodeGlyphsFillTheirCells)
{
    constexpr std::size_t words = 0x1000000 / sizeof(std::uint32_t);
    constexpr std::uint32_t background = 0xff000000;
    std::vector<std::uint32_t> buffer(words, background);
    ps5::demo::Canvas canvas(buffer.data());
    const auto ink = [&](unsigned x, unsigned y)
    {
        std::fill(buffer.begin(), buffer.end(), background);
        (void)x;
        (void)y;
    };
    const auto pixels = [&]()
    {
        std::size_t count = 0;
        for (const auto value : buffer)
            count += value != background;
        return count;
    };
    ink(0, 0);
    EXPECT_TRUE(canvas.glyph(96, 226, 0x2588, ps5::demo::Color::white)); // Full block
    EXPECT_EQ(pixels(), 10U * 20U); // Exactly one cell, every pixel.
    ink(0, 0);
    EXPECT_TRUE(canvas.glyph(96, 226, 0x2500, ps5::demo::Color::white)); // Box line
    EXPECT_GE(pixels(), 10U); // Reaches both edges so adjacent cells join.
    for (const std::uint32_t known :
         {0x00E9U, 0x0416U, 0x03A9U, 0x2192U, 0x2713U, 0xE0B0U, 0x2591U, 0x256DU})
    {
        ink(0, 0);
        EXPECT_TRUE(canvas.glyph(96, 226, known, ps5::demo::Color::white)) << known;
        EXPECT_GT(pixels(), 0U) << known;
    }
    ink(0, 0);
    EXPECT_FALSE(canvas.glyph(96, 226, 0x4E2D, ps5::demo::Color::white)); // No CJK in the atlas.
    EXPECT_GT(pixels(), 0U); // A visible replacement, never a blank that hides text.
    EXPECT_FALSE(canvas.glyph(0xffffffff, 0xffffffff, 0x2588, ps5::demo::Color::white));
}
// "ü" is a "u" with two dots: at every text size the letter itself is the same, so an accented
// letter is as sharp as the plain ones beside it and stands on the same line.
TEST(TerminalFont, AccentedLettersMatchPlainOnesAtEverySize)
{
    constexpr std::size_t words = 0x1000000 / sizeof(std::uint32_t);
    constexpr std::uint32_t background = 0xff000000;
    const auto draw = [&](std::uint32_t code_point, unsigned style)
    {
        std::vector<std::uint32_t> buffer(words, background);
        ps5::demo::Canvas canvas(buffer.data());
        EXPECT_TRUE(canvas.glyph(0, 0, code_point, ps5::demo::Color::white, style));
        return buffer;
    };
    for (const unsigned style : {1U, 2U, 3U, 4U})
    {
        const unsigned width = term::text_metrics::advance(style),
                       height = term::text_metrics::height(style);
        const auto plain = draw('u', style), accented = draw(0x00FC, style);
        unsigned ink = 0, different = 0;
        for (unsigned y = height * 6 / 10; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
            {
                const std::size_t at = static_cast<std::size_t>(y) * 1920 + x;
                ink += plain[at] != background;
                different += plain[at] != accented[at];
            }
        EXPECT_GT(ink, 0U) << style;
        EXPECT_EQ(different, 0U) << style;
        // A full block still fills its cell, so drawn boxes have no gaps.
        const auto block = draw(0x2588, style);
        EXPECT_EQ(static_cast<unsigned>(std::count(block.begin(), block.end(), 0xffffffffU)),
                  width * height)
            << style;
    }
}
// Where the PS5 keeps the pixel x, y: the formula the renderer drew with before it had a frame
// of its own in ordinary memory.
std::size_t on_screen(unsigned x, unsigned y)
{
    const unsigned offset = ((y << 4) & 0x70U) ^ ((y << 5) & 0xf00U) ^ ((y << 9) & 0x1000U) ^
                            ((y << 8) & 0x4000U) ^ ((x << 2) & 0xcU) ^ ((x << 5) & 0x380U) ^
                            ((x << 4) & 0x400U) ^ ((x << 6) & 0x800U) ^ ((x << 9) & 0xa000U);
    return ((static_cast<std::size_t>((y >> 7) * 15 + (x >> 7)) << 16) + offset) / 4;
}
TEST(Presenter, SendsOnlyWhatChangedToBothBuffers)
{
    constexpr std::size_t words = 1920 * 1152, screen_words = 0x1000000 / 4;
    std::vector<std::uint32_t> now(words), before(words), screens[2];
    for (auto &screen : screens)
        screen.assign(screen_words, 0);
    for (std::size_t i = 0; i < words; ++i)
        now[i] = static_cast<std::uint32_t>(i * 2654435761U);
    ps5::demo::Presenter presenter;
    presenter.all();
    for (unsigned buffer = 0; buffer < 2; ++buffer)
    {
        EXPECT_EQ(presenter.send(now.data(), screens[buffer].data(), buffer),
                  ps5::demo::Presenter::blocks);
        EXPECT_EQ(presenter.send(now.data(), screens[buffer].data(), buffer), 0U);
    }
    std::size_t wrong = 0;
    for (unsigned y = 0; y < 1080; ++y)
        for (unsigned x = 0; x < 1920; ++x)
            wrong += screens[0][on_screen(x, y)] != now[y * 1920U + x];
    EXPECT_EQ(wrong, 0U);

    before = now;
    now[700U * 1920U + 1000U] ^= 1U;
    presenter.changed(now.data(), before.data());
    EXPECT_EQ(presenter.send(now.data(), screens[0].data(), 0), 1U);
    before = now; // The next frame is the same, but the other buffer still lacks the change.
    presenter.changed(now.data(), before.data());
    EXPECT_EQ(presenter.send(now.data(), screens[1].data(), 1), 1U);
    EXPECT_EQ(presenter.send(now.data(), screens[0].data(), 0), 0U);
    EXPECT_EQ(screens[0][on_screen(1000, 700)], now[700U * 1920U + 1000U]);
    EXPECT_EQ(screens[0], screens[1]);
}
TEST(Shapes, SmoothEdgesStayInsideTheFrame)
{
    constexpr std::size_t words = 1920 * 1080;
    constexpr std::uint32_t black = 0xff000000, guard = 0x12345678;
    std::vector<std::uint32_t> buffer(words + 1920, black);
    std::fill(buffer.begin() + words, buffer.end(), guard);
    ps5::demo::Canvas canvas(buffer.data());
    const auto white = ps5::demo::Color::white;
    canvas.rounded(100, 100, 60, 40, 12, white);
    EXPECT_EQ(buffer[100 * 1920 + 100], black);       // the corner is cut
    EXPECT_EQ(buffer[120 * 1920 + 130], 0xffffffffU); // the middle is not
    EXPECT_EQ(buffer[100 * 1920 + 130], 0xffffffffU);
    std::size_t between = 0;
    for (unsigned y = 100; y < 112; ++y)
        for (unsigned x = 100; x < 112; ++x)
        {
            const auto value = buffer[y * 1920 + x];
            between += value != black && value != 0xffffffffU;
            EXPECT_EQ(value, buffer[(239 - y) * 1920 + x]) << x << ' ' << y; // the same below
        }
    EXPECT_GT(between, 5U);
    canvas.outline(300, 100, 60, 40, 12, 2, white);
    EXPECT_EQ(buffer[120 * 1920 + 300], 0xffffffffU);
    EXPECT_EQ(buffer[120 * 1920 + 330], black);
    // Off the edges, in any size: nothing outside the frame is written.
    canvas.rounded(1900, 1070, 400, 400, 24, white);
    canvas.outline(1900, 1070, 400, 400, 24, 3, white);
    canvas.glow(1900, 1060, 400, 400, 14, 40, white, 200);
    canvas.glow(0, 0, 10, 10, 14, 40, white, 200);
    canvas.ring(1915, 1075, 20, 3, white);
    canvas.circle(2, 2, 20, white);
    canvas.line(1900, 1060, 1940, 1100, 4, white);
    canvas.line(-10, -10, 5, 5, 4, white);
    canvas.gradient(1000, 400, ps5::demo::Color::panel, white);
    canvas.shade(ps5::demo::Color::panel, 128);
    for (std::size_t i = words; i < buffer.size(); ++i)
        ASSERT_EQ(buffer[i], guard);
}
TEST(Shapes, ShadeGoesPartOfTheWay)
{
    std::vector<std::uint32_t> buffer(1920 * 1080, 0xff204060);
    ps5::demo::Canvas canvas(buffer.data());
    canvas.shade(static_cast<ps5::demo::Color>(0xff000000), 128);
    EXPECT_EQ(buffer.front(), 0xff102030U);
    EXPECT_EQ(buffer.back(), 0xff102030U);
    canvas.shade(static_cast<ps5::demo::Color>(0xffffffff), 0);
    EXPECT_EQ(buffer.front(), 0xff102030U);
}
} // namespace
