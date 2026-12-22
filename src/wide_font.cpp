// PS5Term - the terminal's wide glyphs. GPL-3.0-or-later
#include "wide_font.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <new>
#include <unistd.h>
namespace term::wide_font
{
namespace
{
constexpr char magic[8] = {'P', 'S', '5', 'T', 'W', 'F', '1', 0};
constexpr std::size_t header = 20, max_glyphs = 80000, cache_slots = 1024;
char path_[256] = "/app0/assets/fonts/wide.bin";
int file_ = -1;
bool tried_ = false;
std::size_t count_ = 0;
std::unique_ptr<std::uint32_t[]> codes_;
struct Slot
{
    std::uint32_t code = 0; // 0: empty
    std::uint8_t bytes[glyph_bytes];
};
std::unique_ptr<Slot[]> cache_;

bool read_at(std::size_t offset, void *out, std::size_t size) noexcept
{
    auto *bytes = static_cast<unsigned char *>(out);
    std::size_t done = 0;
    while (done < size)
    {
        const auto got =
            ::pread(file_, bytes + done, size - done, static_cast<off_t>(offset + done));
        if (got > 0)
            done += static_cast<std::size_t>(got);
        else if (got == 0 || errno != EINTR)
            return false;
    }
    return true;
}
std::uint32_t little(const unsigned char *bytes) noexcept
{
    return static_cast<std::uint32_t>(bytes[0]) | static_cast<std::uint32_t>(bytes[1]) << 8 |
           static_cast<std::uint32_t>(bytes[2]) << 16 | static_cast<std::uint32_t>(bytes[3]) << 24;
}
void close_file() noexcept
{
    if (file_ >= 0)
        ::close(file_);
    file_ = -1;
    count_ = 0;
    codes_.reset();
    cache_.reset();
}
// Opens the file and reads its index once; any failure leaves the font empty for good
// (a missing file must not be probed again on every glyph of every frame).
void open_file() noexcept
{
    if (tried_)
        return;
    tried_ = true;
    file_ = ::open(path_, O_RDONLY | O_CLOEXEC);
    if (file_ < 0)
        return;
    unsigned char head[header];
    if (!read_at(0, head, sizeof head) || std::memcmp(head, magic, sizeof magic) != 0)
    {
        close_file();
        return;
    }
    const auto total = little(head + 8);
    if (!total || total > max_glyphs || little(head + 12) != cell || little(head + 16) != cell)
    {
        close_file();
        return;
    }
    codes_.reset(new (std::nothrow) std::uint32_t[total]);
    cache_.reset(new (std::nothrow) Slot[cache_slots]);
    std::unique_ptr<unsigned char[]> raw(new (std::nothrow) unsigned char[total * 4u]);
    if (!codes_ || !cache_ || !raw || !read_at(header, raw.get(), total * 4u))
    {
        close_file();
        return;
    }
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < total; ++i)
    {
        codes_[i] = little(raw.get() + i * 4);
        if (codes_[i] <= previous) // ascending, never zero: the search depends on it
        {
            close_file();
            return;
        }
        previous = codes_[i];
    }
    count_ = total;
}
} // namespace
void set_path(const char *path) noexcept
{
    close_file();
    tried_ = false;
    std::size_t size = 0;
    while (path[size] && size + 1 < sizeof path_)
    {
        path_[size] = path[size];
        ++size;
    }
    path_[size] = 0;
}
std::size_t count() noexcept
{
    open_file();
    return count_;
}
const std::uint8_t *glyph(std::uint32_t code_point) noexcept
{
    open_file();
    if (!count_ || !code_point)
        return nullptr;
    auto &slot = cache_[(code_point * 2654435761u) >> 22]; // 10 bits: cache_slots
    if (slot.code == code_point)
        return slot.bytes;
    std::size_t low = 0, high = count_;
    while (low < high)
    {
        const auto middle = low + (high - low) / 2;
        if (codes_[middle] < code_point)
            low = middle + 1;
        else
            high = middle;
    }
    if (low == count_ || codes_[low] != code_point)
        return nullptr;
    if (!read_at(header + count_ * 4 + low * glyph_bytes, slot.bytes, glyph_bytes))
    {
        slot.code = 0;
        return nullptr;
    }
    slot.code = code_point;
    return slot.bytes;
}
} // namespace term::wide_font
