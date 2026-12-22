// PS5Term - console facts. GPL-3.0-or-later
#include "console_info.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#if defined(__PROSPERO__)
extern "C"
{
    int sceKernelSendNotificationRequest(std::uint32_t device, void *request, std::size_t size,
                                         int blocking);
    int sceKernelGetCpuTemperature(int *temperature);
    int sceKernelGetSocSensorTemperature(int sensor, int *temperature);
    long sceKernelGetCpuFrequency(void);
    int _fstatfs(int descriptor, void *buffer);
}
#else
#include <sys/param.h>
#if defined(__APPLE__)
#include <sys/mount.h>
#else
#include <sys/vfs.h>
#endif
#endif
namespace term::platform
{
namespace
{
#if defined(__PROSPERO__)
struct NotificationRequest
{
    std::uint8_t reserved[45];
    char message[3075];
};
// FreeBSD 11 struct statfs, as the PS5 kernel fills it (472 bytes).
struct KernelStatfs
{
    std::uint32_t version, type;
    std::uint64_t flags, block_size, io_size, blocks, free_blocks;
    std::int64_t available_blocks;
    std::uint64_t files;
    std::int64_t free_files;
    std::uint64_t sync_writes, async_writes, sync_reads, async_reads, spare[10];
    std::uint32_t name_max, owner;
    std::int32_t fsid[2];
    char char_spare[80], type_name[16], source[88], mounted_on[88];
};
static_assert(sizeof(KernelStatfs) == 472);
#endif
void copy(char *out, std::size_t capacity, const char *text) noexcept
{
    std::size_t size = 0;
    while (size + 1 < capacity && text[size])
    {
        out[size] = text[size];
        ++size;
    }
    out[size] = 0;
}
} // namespace
bool notify(std::string_view text) noexcept
{
#if defined(__PROSPERO__)
    // Too large for a thread's stack on the console; one request at a time is fine here.
    static NotificationRequest request;
    std::memset(&request, 0, sizeof request);
    const auto size = text.size() < sizeof request.message - 1 ? text.size()
                                                               : sizeof request.message - 1;
    std::memcpy(request.message, text.data(), size);
    return sceKernelSendNotificationRequest(0, &request, sizeof request, 0) == 0;
#else
    (void)text;
    return false;
#endif
}
Temperatures temperatures() noexcept
{
    Temperatures result;
#if defined(__PROSPERO__)
    int value = 0;
    if (sceKernelGetCpuTemperature(&value) == 0 && value > 0 && value < 150)
    {
        result.cpu = value;
        result.cpu_known = true;
    }
    value = 0;
    if (sceKernelGetSocSensorTemperature(0, &value) == 0 && value > 0 && value < 150)
    {
        result.soc = value;
        result.soc_known = true;
    }
    const long hertz = sceKernelGetCpuFrequency();
    if (hertz > 0)
    {
        result.frequency_mhz = hertz / 1000000;
        result.frequency_known = result.frequency_mhz > 0;
    }
#endif
    return result;
}
int filesystem(const char *path, Filesystem &out) noexcept
{
    out = {};
#if defined(__PROSPERO__)
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return errno;
    KernelStatfs info{};
    const int result = _fstatfs(fd, &info);
    const int failure = errno;
    ::close(fd);
    if (result < 0)
        return failure ? failure : EIO;
    out.block_size = info.block_size;
    out.blocks = info.blocks;
    out.free_blocks = info.free_blocks;
    out.available_blocks = info.available_blocks > 0
                               ? static_cast<std::uint64_t>(info.available_blocks)
                               : 0;
    copy(out.type, sizeof out.type, info.type_name);
    copy(out.mounted_on, sizeof out.mounted_on, info.mounted_on);
    copy(out.source, sizeof out.source, info.source);
    return 0;
#else
    struct statfs info;
    if (::statfs(path, &info) < 0)
        return errno;
    out.block_size = static_cast<std::uint64_t>(info.f_bsize);
    out.blocks = static_cast<std::uint64_t>(info.f_blocks);
    out.free_blocks = static_cast<std::uint64_t>(info.f_bfree);
    out.available_blocks = static_cast<std::uint64_t>(info.f_bavail);
#if defined(__APPLE__)
    copy(out.type, sizeof out.type, info.f_fstypename);
    copy(out.mounted_on, sizeof out.mounted_on, info.f_mntonname);
    copy(out.source, sizeof out.source, info.f_mntfromname);
#else
    copy(out.type, sizeof out.type, "fs");
    copy(out.mounted_on, sizeof out.mounted_on, path);
#endif
    return 0;
#endif
}
bool title_id(std::string_view name) noexcept
{
    if (name.size() != 9)
        return false;
    for (std::size_t i = 0; i < 9; ++i)
        if (i < 4 ? (name[i] < 'A' || name[i] > 'Z') : (name[i] < '0' || name[i] > '9'))
            return false;
    return true;
}
std::size_t title_name(std::string_view json, char *out, std::size_t capacity) noexcept
{
    constexpr std::string_view key = "\"titleName\"";
    auto at = json.find(key);
    if (at == std::string_view::npos || !capacity)
        return 0;
    at += key.size();
    while (at < json.size() && (json[at] == ' ' || json[at] == '\t' || json[at] == '\n' ||
                                json[at] == '\r' || json[at] == ':'))
        ++at;
    if (at >= json.size() || json[at] != '"')
        return 0;
    std::size_t size = 0;
    for (++at; at < json.size() && json[at] != '"' && size + 1 < capacity; ++at)
    {
        char ch = json[at];
        if (ch == '\\' && at + 1 < json.size())
        {
            ch = json[++at];
            if (ch == 'u')
            {
                // \uXXXX: ASCII as itself, anything else as '?' (the terminal font decides
                // what non-ASCII it can show; raw UTF-8 in the file passes through).
                unsigned code = 0;
                bool valid = at + 4 < json.size();
                for (unsigned i = 1; valid && i <= 4; ++i)
                {
                    const char digit = json[at + i];
                    const int value = digit >= '0' && digit <= '9'   ? digit - '0'
                                      : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10
                                      : digit >= 'A' && digit <= 'F' ? digit - 'A' + 10
                                                                     : -1;
                    valid = value >= 0;
                    code = code * 16 + static_cast<unsigned>(value < 0 ? 0 : value);
                }
                if (!valid)
                    break;
                at += 4;
                ch = code >= 0x20 && code < 0x7f ? static_cast<char>(code) : '?';
            }
            else if (ch == 'n' || ch == 't' || ch == 'r')
                ch = ' ';
        }
        if (static_cast<unsigned char>(ch) < 0x20)
            ch = ' ';
        out[size++] = ch;
    }
    out[size] = 0;
    return size;
}
} // namespace term::platform
