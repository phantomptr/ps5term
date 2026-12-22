// PS5Term - `ps5` from inside Linux. GPL-3.0-or-later
#include "linux_bridge.hpp"
#include "platform/directory.hpp"
#include "small_file.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <new>
#include <sys/stat.h>
#include <unistd.h>
namespace term
{
namespace
{
constexpr std::uint64_t scan_interval = 250000; // microseconds
// A request name the guest may choose: letters, digits, dot, dash; nothing path-like.
bool safe_id(std::string_view id) noexcept
{
    if (id.empty() || id.size() > 48 || id[0] == '.')
        return false;
    for (const char ch : id)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              ch == '.' || ch == '-'))
            return false;
    return true;
}
} // namespace
bool LinuxBridge::permitted(std::string_view command) noexcept
{
    for (std::size_t at = 0; at < allowed.size();)
    {
        auto end = allowed.find(' ', at);
        if (end == std::string_view::npos)
            end = allowed.size();
        if (allowed.substr(at, end - at) == command)
            return true;
        at = end + 1;
    }
    return false;
}
bool LinuxBridge::command_line(std::string_view request, char *out, std::size_t capacity) noexcept
{
    std::size_t size = 0;
    bool first = true;
    while (!request.empty())
    {
        const auto end = request.find('\n');
        const auto argument = request.substr(0, end);
        request = end == std::string_view::npos ? std::string_view{} : request.substr(end + 1);
        if (first)
        {
            if (!permitted(argument))
                return false;
            first = false;
        }
        // 'argument' with each ' written as '\'': nothing in it is an operator or a variable.
        if (size + 3 > capacity)
            return false;
        if (size)
            out[size++] = ' ';
        out[size++] = '\'';
        for (const char ch : argument)
        {
            if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f)
                return false;
            const std::string_view piece = ch == '\'' ? std::string_view("'\\''")
                                                      : std::string_view(&ch, 1);
            if (size + piece.size() + 2 > capacity)
                return false;
            std::memcpy(out + size, piece.data(), piece.size());
            size += piece.size();
        }
        out[size++] = '\'';
    }
    if (first || size >= capacity)
        return false;
    out[size] = 0;
    return true;
}
bool LinuxBridge::take_request() noexcept
{
    std::unique_ptr<platform::DirectoryCursor> cursor(new (std::nothrow) platform::DirectoryCursor);
    if (!cursor || !cursor->open(directory_))
        return false;
    std::string_view name;
    char found[64] = "";
    for (unsigned seen = 0; seen < 256; ++seen)
    {
        if (cursor->next(name) != platform::DirectoryStep::entry)
            break;
        if (name.size() > 4 && name.substr(name.size() - 4) == ".req" &&
            safe_id(name.substr(0, name.size() - 4)))
        {
            std::snprintf(found, sizeof found, "%.*s", static_cast<int>(name.size() - 4),
                          name.data());
            break;
        }
    }
    cursor->close();
    if (!found[0])
        return false;
    std::snprintf(id_.data(), id_.size(), "%s", found);
    char path[1100], request[max_request], line[max_request * 4 + 16];
    std::snprintf(path, sizeof path, "%s/%s.req", directory_, id_.data());
    const auto size = small_file::read(path, request, sizeof request);
    ::unlink(path); // Taken, whatever it holds: a bad request is answered, not retried.
    output_size_ = 0;
    if (!output_)
        output_.reset(new (std::nothrow) char[max_output]);
    if (!output_)
        return false;
    std::string_view text(request, size > 0 ? static_cast<std::size_t>(size) : 0);
    while (!text.empty() && text.back() == '\n')
        text.remove_suffix(1);
    if (size <= 0 || !command_line(text, line, sizeof line) || !shell_.submit(line))
    {
        constexpr std::string_view refusal =
            "ps5: commands are: notify TEXT, temps, df [-h] [PATH], games, sysinfo, uptime, "
            "free [-h]\n";
        std::memcpy(output_.get(), refusal.data(), refusal.size());
        output_size_ = refusal.size();
        finish(2);
        return true;
    }
    running_ = true;
    return true;
}
void LinuxBridge::collect() noexcept
{
    char bytes[2048];
    for (unsigned which = 0; which < 2; ++which)
        for (;;)
        {
            const auto count = which ? shell_.read_error(bytes, sizeof bytes)
                                     : shell_.read(bytes, sizeof bytes);
            if (!count)
                break;
            const auto room = max_output - output_size_;
            std::memcpy(output_.get() + output_size_, bytes, count < room ? count : room);
            output_size_ += count < room ? count : room;
        }
}
void LinuxBridge::finish(int status) noexcept
{
    running_ = false;
    char path[1100], text[16];
    std::snprintf(path, sizeof path, "%s/%s.out", directory_, id_.data());
    const bool wrote = small_file::replace(directory_, path, {output_.get(), output_size_});
    // The status last: the guest waits for it, and then the output is complete.
    std::snprintf(path, sizeof path, "%s/%s.status", directory_, id_.data());
    const int length = std::snprintf(text, sizeof text, "%d\n", wrote ? status : 1);
    (void)small_file::replace(directory_, path, {text, static_cast<std::size_t>(length)});
    id_[0] = 0;
}
void LinuxBridge::tick(std::uint64_t now) noexcept
{
    if (running_)
    {
        // A few steps a frame: these commands finish in one or two.
        for (unsigned step = 0; step < 16 && shell_.busy(); ++step)
        {
            shell_.tick();
            collect();
        }
        if (!shell_.busy())
        {
            collect();
            finish(shell_.exit_status());
        }
        return;
    }
    if (now < next_scan_)
        return;
    next_scan_ = now + scan_interval;
    if (!prepared_)
    {
        // The guest writes here through the shared folder, as the app itself: 0700 is enough.
        prepared_ = (::mkdir(directory_, 0700) == 0 || errno == EEXIST);
        if (!prepared_)
            return;
    }
    (void)take_request();
}
void LinuxBridge::stop() noexcept
{
    if (running_)
    {
        shell_.interrupt();
        for (unsigned step = 0; step < 4; ++step)
            shell_.tick();
        collect();
        running_ = false;
    }
    id_[0] = 0;
    std::unique_ptr<platform::DirectoryCursor> cursor(new (std::nothrow) platform::DirectoryCursor);
    if (!cursor || !cursor->open(directory_))
        return;
    std::string_view name;
    for (unsigned seen = 0; seen < 1024; ++seen)
    {
        if (cursor->next(name) != platform::DirectoryStep::entry)
            break;
        const auto dot = name.rfind('.');
        if (dot == std::string_view::npos || !safe_id(name.substr(0, dot)))
            continue;
        const auto kind = name.substr(dot);
        if (kind != ".req" && kind != ".out" && kind != ".status" && kind != ".tmp" &&
            kind != ".new")
            continue;
        char path[1100];
        std::snprintf(path, sizeof path, "%s/%.*s", directory_, static_cast<int>(name.size()),
                      name.data());
        ::unlink(path);
    }
}
} // namespace term
