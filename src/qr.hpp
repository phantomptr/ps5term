// PS5Term - QR codes for text a phone should pick up (an SSH address, a link).
// GPL-3.0-or-later. The encoder is Project Nayuki's (third_party/qrcodegen, MIT).
#pragma once
#include <array>
#include <cstddef>
#include <string_view>
namespace term::qr
{
// Up to version 10 (57 modules a side): 271 bytes of text at the lowest error correction.
inline constexpr int max_version = 10, max_size = 57, quiet = 2;
inline constexpr std::size_t max_text = 271;
struct Code
{
    int size = 0; // modules a side; 0 when there is no code
    std::array<unsigned char, 512> data{};
    bool dark(int x, int y) const noexcept; // false outside the code
};
// False when the text is empty or too long for a version-10 code.
bool encode(std::string_view text, Code &code) noexcept;
// The code as terminal text: half blocks, black on white, with a quiet zone, each line
// ending in "\n". Two modules share a character cell, so it is about as tall as it is wide.
// Returns the bytes written, or 0 when `capacity` is too small (see art_capacity).
inline constexpr std::size_t art_capacity = 8192;
std::size_t terminal_art(const Code &code, char *out, std::size_t capacity) noexcept;
} // namespace term::qr
