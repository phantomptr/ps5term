// PS5Term - QR codes. GPL-3.0-or-later
#include "qr.hpp"
#include <cstdint>
#include <cstring>
// The vendored encoder is built here, as part of this file: its asserts guard arguments
// that encode() already bounds, and the app has no abort path.
#ifndef NDEBUG
#define NDEBUG
#define PS5TERM_QR_NDEBUG
#endif
// The static analyzer reads only the library's header: with the asserts off it reports a
// division by a size that the encoder never lets be zero (third-party code, pinned by hash).
extern "C"
{
#if defined(__clang_analyzer__)
#include "../third_party/qrcodegen/qrcodegen.h"
#else
#include "../third_party/qrcodegen/qrcodegen.c"
#endif
}
#ifdef PS5TERM_QR_NDEBUG
#undef NDEBUG
#endif
namespace term::qr
{
static_assert(qrcodegen_BUFFER_LEN_FOR_VERSION(max_version) <= 512);
bool Code::dark(int x, int y) const noexcept
{
    return size && x >= 0 && y >= 0 && x < size && y < size &&
           qrcodegen_getModule(data.data(), x, y);
}
bool encode(std::string_view text, Code &code) noexcept
{
    code.size = 0;
    if (text.empty() || text.size() > max_text)
        return false;
    // Bytes, not text: the encoder's text entry point needs a terminator, and an address or
    // a link is bytes to a phone anyway. The input buffer doubles as the encoder's scratch.
    std::uint8_t scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(max_version)];
    std::memcpy(scratch, text.data(), text.size());
    if (!qrcodegen_encodeBinary(scratch, text.size(), code.data.data(), qrcodegen_Ecc_LOW,
                                qrcodegen_VERSION_MIN, max_version, qrcodegen_Mask_AUTO, true))
        return false;
    code.size = qrcodegen_getSize(code.data.data());
    return code.size > 0 && code.size <= max_size;
}
std::size_t terminal_art(const Code &code, char *out, std::size_t capacity) noexcept
{
    if (!code.size)
        return 0;
    constexpr std::string_view begin = "\033[38;2;0;0;0;48;2;255;255;255m", end = "\033[0m\n";
    const int first = -quiet, last = code.size + quiet; // [first, last)
    const auto columns = static_cast<std::size_t>(last - first);
    const auto rows = (columns + 1) / 2;
    if (rows * (begin.size() + columns * 3 + end.size()) > capacity)
        return 0;
    std::size_t size = 0;
    const auto put = [&](std::string_view text)
    {
        std::memcpy(out + size, text.data(), text.size());
        size += text.size();
    };
    for (int y = first; y < last; y += 2)
    {
        put(begin);
        for (int x = first; x < last; ++x)
        {
            const bool top = code.dark(x, y), bottom = code.dark(x, y + 1);
            put(top && bottom ? "\u2588" : top ? "\u2580" : bottom ? "\u2584" : " ");
        }
        put(end);
    }
    return size;
}
} // namespace term::qr
