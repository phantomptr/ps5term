// PS5Term - facts and small actions of the console itself: a notification, temperatures,
// free space, installed titles. GPL-3.0-or-later. Everything here is read-only except the
// notification, and each call reports failure instead of guessing.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace term::platform
{
// A pop-up on the PS5's screen. False when the system refuses it (or on a host build).
bool notify(std::string_view text) noexcept;

struct Temperatures
{
    bool cpu_known = false, soc_known = false, frequency_known = false;
    int cpu = 0, soc = 0;    // degrees Celsius
    long frequency_mhz = 0;  // CPU clock
};
Temperatures temperatures() noexcept;

struct Filesystem
{
    std::uint64_t block_size = 0, blocks = 0, free_blocks = 0, available_blocks = 0;
    char type[16]{}, mounted_on[88]{}, source[88]{};
};
// The filesystem holding `path`; 0 or an errno.
int filesystem(const char *path, Filesystem &out) noexcept;

// A title's name from a param.json's text ("titleName": the default language's, which
// comes first in the file). Empty when there is none. JSON escapes are decoded; \u escapes
// outside ASCII become '?'.
std::size_t title_name(std::string_view param_json, char *out, std::size_t capacity) noexcept;
// True for a title id such as PPSA01234 or CUSA12345: four capitals and five digits.
bool title_id(std::string_view name) noexcept;
} // namespace term::platform
