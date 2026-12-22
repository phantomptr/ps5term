// PS5Term - what carries over to the next launch: the built-in shell's earlier lines and
// its folder. GPL-3.0-or-later
//
// Kept in /data/ps5term/private (hidden from Linux by the shared folder): what the owner
// typed is theirs. Both files are small and rewritten whole, so a power cut leaves the old
// one or the new one, never half.
#include "app.hpp"
#include "small_file.hpp"
#include <cstdio>
#include <cstring>
namespace term
{
namespace
{
constexpr std::uint64_t directory_check = 2000000; // microseconds between folder checks
constexpr std::size_t history_capacity = 32 * (Editor::limit + 1);
bool session_path(const char *directory, const char *name, char *out, std::size_t size) noexcept
{
    const int length = std::snprintf(out, size, "%s/%s", directory, name);
    return length > 0 && static_cast<std::size_t>(length) < size;
}
} // namespace
void App::load_session() noexcept
{
    char path[300];
    static char bytes[history_capacity]; // Start-up only, on the main thread.
    if (session_path(session_directory_, "history", path, sizeof path))
    {
        const auto size = small_file::read(path, bytes, sizeof bytes);
        std::string_view rest(bytes, size > 0 ? static_cast<std::size_t>(size) : 0);
        while (!rest.empty())
        {
            const auto end = rest.find('\n');
            editor_.remember(rest.substr(0, end));
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        }
    }
    if (session_path(session_directory_, "directory", path, sizeof path))
    {
        char directory[1024];
        const auto size = small_file::read(path, directory, sizeof directory - 1);
        if (size > 1)
        {
            directory[size] = 0;
            if (char *end = std::strchr(directory, '\n'))
                *end = 0;
            if (connection_.restore_shell_directory(directory))
                std::snprintf(session_saved_directory_.data(), session_saved_directory_.size(),
                              "%s", directory);
        }
    }
}
void App::save_history() noexcept
{
    char path[300];
    static char bytes[history_capacity];
    if (!session_path(session_directory_, "history", path, sizeof path))
        return;
    std::size_t size = 0;
    for (std::size_t i = 0; i < editor_.history_count(); ++i)
    {
        const auto line = editor_.history_at(i);
        std::memcpy(bytes + size, line.data(), line.size());
        size += line.size();
        bytes[size++] = '\n';
    }
    (void)small_file::replace(session_directory_, path, {bytes, size});
}
// The built-in shell's folder, saved when it has changed (checked every two seconds).
void App::tick_session() noexcept
{
    if (now_ < session_next_check_)
        return;
    session_next_check_ = now_ + directory_check;
    const auto directory = connection_.shell_directory();
    if (directory.empty() || directory.size() >= session_saved_directory_.size() ||
        directory == std::string_view(session_saved_directory_.data()))
        return;
    char path[300], text[1100];
    if (!session_path(session_directory_, "directory", path, sizeof path))
        return;
    const int length = std::snprintf(text, sizeof text, "%.*s\n", static_cast<int>(directory.size()),
                                     directory.data());
    // Remember it whether or not the write worked: a folder that cannot be written is not
    // retried every two seconds for the rest of the session.
    std::memcpy(session_saved_directory_.data(), directory.data(), directory.size());
    session_saved_directory_[directory.size()] = 0;
    (void)small_file::replace(session_directory_, path, {text, static_cast<std::size_t>(length)});
}
} // namespace term
