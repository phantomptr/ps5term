// PS5Term - console facts. GPL-3.0-or-later
#include "console_info.hpp"
#include <cstring>
#if defined(__PROSPERO__)
extern "C"
{
    int sceKernelSendNotificationRequest(std::uint32_t device, void *request, std::size_t size,
                                         int blocking);
}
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
#endif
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
