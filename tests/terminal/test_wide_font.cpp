// PS5Term - wide glyph file reader. GPL-3.0-or-later
#include "wide_font.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>
using namespace term;
namespace
{
void put32(std::string &out, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        out.push_back(static_cast<char>(value >> (8 * i)));
}
// A file with the given code points; glyph i is filled with the byte i + 1.
std::string file(const std::vector<std::uint32_t> &codes, std::uint32_t cell = 20)
{
    std::string out("PS5TWF1\0", 8);
    put32(out, static_cast<std::uint32_t>(codes.size()));
    put32(out, cell);
    put32(out, cell);
    for (const auto code : codes)
        put32(out, code);
    for (std::size_t i = 0; i < codes.size(); ++i)
        out.append(wide_font::glyph_bytes, static_cast<char>(i + 1));
    return out;
}
void write(const std::string &path, const std::string &bytes)
{
    std::ofstream(path, std::ios::binary) << bytes;
}
} // namespace
int main(int argc, char **argv)
{
    char pattern[] = "/tmp/ps5term-wide-XXXXXX";
    const std::string root = mkdtemp(pattern), path = root + "/wide.bin";
    // No file: no glyphs, and asking again does not fail differently.
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 0 && !wide_font::glyph(0x4E2D) && !wide_font::glyph(0x4E2D));
    write(path, file({0x3042, 0x4E2D, 0x6587, 0xD55C}));
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 4);
    const auto *first = wide_font::glyph(0x3042);
    assert(first && first[0] == 1 && first[wide_font::glyph_bytes - 1] == 1);
    const auto *last = wide_font::glyph(0xD55C);
    assert(last && last[0] == 4);
    assert(wide_font::glyph(0x6587)[100] == 3 && wide_font::glyph(0x4E2D)[0] == 2);
    assert(wide_font::glyph(0x6587)[0] == 3); // from the cache
    assert(!wide_font::glyph(0x4E2E) && !wide_font::glyph(0x3041) && !wide_font::glyph(0xD55D) &&
           !wide_font::glyph(0) && !wide_font::glyph('A'));
    // Damaged files are refused whole: wrong magic, cell size, order, or a short index.
    auto bad = file({0x3042, 0x4E2D});
    bad[0] = 'X';
    write(path, bad);
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 0 && !wide_font::glyph(0x3042));
    write(path, file({0x3042, 0x4E2D}, 16));
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 0);
    write(path, file({0x4E2D, 0x3042}));
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 0);
    write(path, file({0x3042, 0x4E2D}).substr(0, 24));
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 0);
    // A file cut inside its glyphs keeps its index; the missing glyph is simply absent.
    write(path, file({0x3042, 0x4E2D}).substr(0, 20 + 8 + wide_font::glyph_bytes + 10));
    wide_font::set_path(path.c_str());
    assert(wide_font::count() == 2 && wide_font::glyph(0x3042) && !wide_font::glyph(0x4E2D));
    std::system(("rm -rf '" + root + "'").c_str());
    // The shipped font, when given: the characters people expect are there and not blank.
    if (argc > 1)
    {
        wide_font::set_path(argv[1]);
        assert(wide_font::count() > 20000);
        for (const std::uint32_t code : {0x4E2DU, 0x6587U, 0x3042U, 0x30A2U, 0xD55CU, 0xFF21U})
        {
            const auto *glyph = wide_font::glyph(code);
            assert(glyph);
            unsigned ink = 0;
            for (std::size_t i = 0; i < wide_font::glyph_bytes; ++i)
                ink += glyph[i] != 0;
            assert(ink > 10);
        }
        assert(!wide_font::glyph(0x41) && !wide_font::glyph(0x1F600));
    }
    std::puts("PASS: wide font index, lookups, cache, damaged files");
}
