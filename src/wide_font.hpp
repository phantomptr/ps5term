// PS5Term - the terminal's wide glyphs (Chinese, Japanese, Korean). GPL-3.0-or-later
//
// assets/fonts/wide.bin (tools/generate-wide-font.py): an index of code points and one
// 20x20 4-bit bitmap each. Only the index stays in memory; a glyph is read from the file
// when first drawn and kept in a small cache, so a screen of text costs no file reads.
#pragma once
#include <cstddef>
#include <cstdint>
namespace term::wide_font
{
inline constexpr unsigned cell = 20;                        // pixels a side, two terminal cells
inline constexpr std::size_t glyph_bytes = cell * cell / 2; // two pixels a byte
// Where the file is: /app0/assets/fonts/wide.bin on the console. Call before first use
// (or again, to switch files in a test).
void set_path(const char *path) noexcept;
// The glyph's 200 bytes, valid until the next call, or null when the font has no such
// character (or no file). Coverage of pixel (x, y): byte y*10 + x/2, high nibble for even x.
const std::uint8_t *glyph(std::uint32_t code_point) noexcept;
// Glyphs in the file; 0 when it is missing or damaged.
std::size_t count() noexcept;
} // namespace term::wide_font
