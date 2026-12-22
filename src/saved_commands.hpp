// PS5Term - saved commands: lines the user keeps to run again without typing them.
// GPL-3.0-or-later. One command per line in /data/ps5term/commands (editable over SFTP).
#pragma once
#include <array>
#include <cstddef>
#include <string_view>
namespace term
{
class SavedCommands
{
  public:
    static constexpr std::size_t limit = 12, max_length = 240;
    explicit SavedCommands(const char *directory = "/data/ps5term",
                           const char *path = "/data/ps5term/commands") noexcept
        : directory_(directory), path_(path)
    {
    }
    void load() noexcept; // A missing or unreadable file is an empty list.
    std::size_t count() const noexcept
    {
        return count_;
    }
    std::string_view at(std::size_t index) const noexcept
    {
        return index < count_ ? std::string_view(lines_[index].data(), sizes_[index])
                              : std::string_view{};
    }
    enum class Added
    {
        saved,
        duplicate, // already in the list: nothing changes
        full,
        unusable, // empty after cleaning, or longer than max_length
        failed    // the file could not be written; the list is unchanged
    };
    // One line: newlines and tabs become spaces, other control bytes go, ends trimmed.
    Added add(std::string_view command) noexcept;
    bool remove(std::size_t index) noexcept; // false: no such entry or the write failed

  private:
    const char *directory_, *path_;
    std::array<std::array<char, max_length>, limit> lines_{};
    std::array<std::size_t, limit> sizes_{};
    std::size_t count_ = 0;
    bool store() const noexcept;
};
} // namespace term
