// PS5Term - saved commands. GPL-3.0-or-later
#include "saved_commands.hpp"
#include "small_file.hpp"
#include <cstring>
namespace term
{
namespace
{
// Cleans one line into out; returns its length, or max_length + 1 when it does not fit.
std::size_t clean(std::string_view text, char *out) noexcept
{
    std::size_t size = 0;
    for (const char raw : text)
    {
        const auto byte = static_cast<unsigned char>(raw);
        const char ch = (raw == '\n' || raw == '\t' || raw == '\r') ? ' ' : raw;
        if (byte < 0x20 && ch != ' ')
            continue;
        if (byte == 0x7f || (ch == ' ' && size == 0))
            continue;
        if (size == SavedCommands::max_length)
            return SavedCommands::max_length + 1;
        out[size++] = ch;
    }
    while (size && out[size - 1] == ' ')
        --size;
    return size;
}
} // namespace
void SavedCommands::load() noexcept
{
    count_ = 0;
    static constexpr std::size_t capacity = limit * (max_length + 1);
    char bytes[capacity];
    const auto size = small_file::read(path_, bytes, capacity);
    if (size <= 0)
        return;
    std::string_view rest(bytes, static_cast<std::size_t>(size));
    while (!rest.empty() && count_ < limit)
    {
        const auto end = rest.find('\n');
        const auto line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        char cleaned[max_length];
        const auto length = clean(line, cleaned);
        if (!length || length > max_length)
            continue;
        std::memcpy(lines_[count_].data(), cleaned, length);
        sizes_[count_++] = length;
    }
}
bool SavedCommands::store() const noexcept
{
    char bytes[limit * (max_length + 1)];
    std::size_t size = 0;
    for (std::size_t i = 0; i < count_; ++i)
    {
        std::memcpy(bytes + size, lines_[i].data(), sizes_[i]);
        size += sizes_[i];
        bytes[size++] = '\n';
    }
    return small_file::replace(directory_, path_, {bytes, size});
}
SavedCommands::Added SavedCommands::add(std::string_view command) noexcept
{
    char cleaned[max_length];
    const auto length = clean(command, cleaned);
    if (!length || length > max_length)
        return Added::unusable;
    for (std::size_t i = 0; i < count_; ++i)
        if (at(i) == std::string_view(cleaned, length))
            return Added::duplicate;
    if (count_ == limit)
        return Added::full;
    std::memcpy(lines_[count_].data(), cleaned, length);
    sizes_[count_++] = length;
    if (store())
        return Added::saved;
    --count_;
    return Added::failed;
}
bool SavedCommands::remove(std::size_t index) noexcept
{
    if (index >= count_)
        return false;
    const auto line = lines_[index];
    const auto size = sizes_[index];
    for (std::size_t i = index; i + 1 < count_; ++i)
    {
        lines_[i] = lines_[i + 1];
        sizes_[i] = sizes_[i + 1];
    }
    --count_;
    if (store())
        return true;
    for (std::size_t i = count_; i > index; --i) // Put it back: the file still has it.
    {
        lines_[i] = lines_[i - 1];
        sizes_[i] = sizes_[i - 1];
    }
    lines_[index] = line;
    sizes_[index] = size;
    ++count_;
    return false;
}
} // namespace term
