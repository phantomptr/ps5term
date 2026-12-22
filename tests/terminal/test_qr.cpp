// PS5Term - QR code checks. GPL-3.0-or-later
#include "qr.hpp"
#include <cassert>
#include <cstdio>
#include <string>
using namespace term;
int main(int argc, char **argv)
{
    qr::Code code;
    assert(!qr::encode("", code) && code.size == 0);
    assert(qr::encode("ssh://linux@192.168.86.99:2222", code));
    assert(code.size == 25); // version 2 holds 32 bytes at the lowest correction
    const int far = code.size - 7;
    // Finder patterns: dark corners and centre, light ring.
    for (const auto [x, y] : {std::pair{0, 0}, {far, 0}, {0, far}})
    {
        assert(code.dark(x, y) && code.dark(x + 6, y + 6) && code.dark(x + 3, y + 3));
        assert(!code.dark(x + 1, y + 1) && !code.dark(x + 5, y + 5));
    }
    assert(!code.dark(-1, 0) && !code.dark(0, code.size));
    char art[qr::art_capacity];
    const auto size = qr::terminal_art(code, art, sizeof art);
    assert(size);
    std::string text(art, size);
    std::size_t lines = 0;
    for (const char c : text)
        lines += c == '\n';
    assert(lines == (static_cast<std::size_t>(code.size) + 2 * qr::quiet + 1) / 2);
    assert(text.find("\033[38;2;0;0;0;48;2;255;255;255m") == 0 &&
           text.rfind("\033[0m\n") == text.size() - 5);
    assert(qr::terminal_art(code, art, 500) == 0);
    std::string longest(qr::max_text, 'a');
    assert(qr::encode(longest, code) && code.size == qr::max_size);
    assert(qr::terminal_art(code, art, sizeof art));
    assert(!qr::encode(longest + "a", code) && code.size == 0);
    if (argc > 2) // test_qr TEXT FILE: one line per row, # dark, for an outside decoder
    {
        assert(qr::encode(argv[1], code));
        FILE *f = std::fopen(argv[2], "w");
        assert(f);
        for (int y = 0; y < code.size; ++y)
        {
            for (int x = 0; x < code.size; ++x)
                std::fputc(code.dark(x, y) ? '#' : '.', f);
            std::fputc('\n', f);
        }
        std::fclose(f);
    }
    std::puts("PASS: QR encode, finder patterns, terminal art, size limits");
}
