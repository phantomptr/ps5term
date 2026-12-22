// PS5Term - small settings files in /data/ps5term: read whole, replace atomically.
// GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <string_view>
namespace term::small_file
{
// The file's bytes (at most capacity); -1 when it is missing, unreadable or larger.
long read(const char *path, char *out, std::size_t capacity) noexcept;
// Writes path.new, syncs and renames it over path; creates `directory` (0700) if needed.
bool replace(const char *directory, const char *path, std::string_view bytes) noexcept;
} // namespace term::small_file
