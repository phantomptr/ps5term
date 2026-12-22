// PS5Term - small settings files. GPL-3.0-or-later
#include "small_file.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace term::small_file
{
long read(const char *path, char *out, std::size_t capacity) noexcept
{
    const int fd = ::open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    std::size_t size = 0;
    bool ok = true;
    while (ok)
    {
        if (size == capacity)
        {
            char extra;
            ok = ::read(fd, &extra, 1) == 0; // Anything more: too large to be ours.
            break;
        }
        const auto count = ::read(fd, out + size, capacity - size);
        if (count < 0)
            ok = errno == EINTR;
        else if (count == 0)
            break;
        else
            size += static_cast<std::size_t>(count);
    }
    ::close(fd);
    return ok ? static_cast<long>(size) : -1;
}
bool replace(const char *directory, const char *path, std::string_view bytes) noexcept
{
    if (::mkdir(directory, 0700) < 0 && errno != EEXIST)
        return false;
    char temporary[1024];
    if (std::snprintf(temporary, sizeof temporary, "%s.new", path) >=
        static_cast<int>(sizeof temporary))
        return false;
    const int fd =
        ::open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    bool ok = true;
    for (std::size_t sent = 0; ok && sent < bytes.size();)
    {
        const auto count = ::write(fd, bytes.data() + sent, bytes.size() - sent);
        if (count > 0)
            sent += static_cast<std::size_t>(count);
        else
            ok = count < 0 && errno == EINTR;
    }
    ok = ok && ::fsync(fd) == 0;
    if (::close(fd))
        ok = false;
    if (ok)
        ok = ::rename(temporary, path) == 0;
    if (!ok)
        ::unlink(temporary);
    return ok;
}
} // namespace term::small_file
