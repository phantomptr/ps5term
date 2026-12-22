// PS5Term - ports opened into Linux. GPL-3.0-or-later
#include "linux_ports.hpp"
#include "small_file.hpp"
#include <cstdio>
namespace term
{
namespace
{
std::string_view word(std::string_view &text) noexcept
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    std::size_t size = 0;
    while (size < text.size() && text[size] != ' ' && text[size] != '\t')
        ++size;
    const auto result = text.substr(0, size);
    text.remove_prefix(size);
    return result;
}
bool number(std::string_view text, unsigned &value) noexcept
{
    if (text.empty() || text.size() > 5)
        return false;
    value = 0;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
            return false;
        value = value * 10 + static_cast<unsigned>(ch - '0');
    }
    return value >= 1 && value <= 65535;
}
} // namespace
bool LinuxPorts::valid(LinuxPort port) noexcept
{
    return port.host >= lowest && port.host != ssh && port.guest >= 1;
}
bool LinuxPorts::parse(std::string_view text, LinuxPort &port) noexcept
{
    while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
    auto first = word(text);
    port = {};
    if (first == "udp" || first == "tcp")
    {
        port.udp = first == "udp";
        first = word(text);
    }
    unsigned host = 0, guest = 0;
    if (!number(first, host))
        return false;
    const auto second = word(text);
    if (second.empty())
        guest = host;
    else if (!number(second, guest))
        return false;
    if (!word(text).empty())
        return false;
    port.host = static_cast<std::uint16_t>(host);
    port.guest = static_cast<std::uint16_t>(guest);
    return valid(port);
}
void LinuxPorts::load() noexcept
{
    count_ = 0;
    char bytes[512];
    const auto size = small_file::read(path_, bytes, sizeof bytes);
    if (size <= 0)
        return;
    std::string_view rest(bytes, static_cast<std::size_t>(size));
    while (!rest.empty() && count_ < limit)
    {
        const auto end = rest.find('\n');
        const auto line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        LinuxPort port;
        if (!parse(line, port))
            continue;
        bool known = false;
        for (std::size_t i = 0; i < count_; ++i)
            known = known || (ports_[i].host == port.host && ports_[i].udp == port.udp);
        if (!known)
            ports_[count_++] = port;
    }
}
bool LinuxPorts::store() const noexcept
{
    char bytes[512];
    std::size_t size = 0;
    for (std::size_t i = 0; i < count_; ++i)
        size += static_cast<std::size_t>(std::snprintf(bytes + size, sizeof bytes - size,
                                                       "%s %u %u\n", ports_[i].udp ? "udp" : "tcp",
                                                       ports_[i].host, ports_[i].guest));
    return small_file::replace(directory_, path_, {bytes, size});
}
LinuxPorts::Result LinuxPorts::add(LinuxPort port) noexcept
{
    if (!valid(port))
        return Result::invalid;
    for (std::size_t i = 0; i < count_; ++i)
        if (ports_[i].host == port.host && ports_[i].udp == port.udp)
            return Result::duplicate;
    if (count_ == limit)
        return Result::full;
    ports_[count_++] = port;
    if (store())
        return Result::done;
    --count_;
    return Result::failed;
}
LinuxPorts::Result LinuxPorts::remove(unsigned host, bool udp) noexcept
{
    for (std::size_t i = 0; i < count_; ++i)
    {
        if (ports_[i].host != host || ports_[i].udp != udp)
            continue;
        const auto saved = ports_;
        for (std::size_t j = i; j + 1 < count_; ++j)
            ports_[j] = ports_[j + 1];
        --count_;
        if (store())
            return Result::done;
        ports_ = saved;
        ++count_;
        return Result::failed;
    }
    return Result::missing;
}
} // namespace term
