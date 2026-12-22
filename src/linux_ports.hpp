// PS5Term - ports opened into Linux: a port on the PS5 that reaches a server in the guest.
// GPL-3.0-or-later
//
// The owner's list lives in /data/ps5term/linux/ports, one "tcp|udp PS5-PORT LINUX-PORT" a
// line. Linux itself cannot see or change that folder. The list is read when Linux starts.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace term
{
struct LinuxPort
{
    std::uint16_t host = 0, guest = 0;
    bool udp = false;
    bool operator==(const LinuxPort &) const noexcept = default;
};
class LinuxPorts
{
  public:
    static constexpr std::size_t limit = 8;
    // PS5 ports below 1024 are the system's; 2222 is PS5Term's own SSH.
    static constexpr unsigned lowest = 1024, ssh = 2222;
    explicit LinuxPorts(const char *directory = "/data/ps5term/linux",
                        const char *path = "/data/ps5term/linux/ports") noexcept
        : directory_(directory), path_(path)
    {
    }
    void load() noexcept; // A missing, unreadable or damaged file is an empty list.
    std::size_t count() const noexcept
    {
        return count_;
    }
    LinuxPort at(std::size_t index) const noexcept
    {
        return index < count_ ? ports_[index] : LinuxPort{};
    }
    enum class Result
    {
        done,
        invalid,   // not a usable port number
        duplicate, // that PS5 port (same protocol) is already listed
        full,
        missing, // remove: no such entry
        failed   // the file could not be written; the list is unchanged
    };
    Result add(LinuxPort port) noexcept;
    Result remove(unsigned host, bool udp) noexcept;
    static bool valid(LinuxPort port) noexcept;
    // "8080", "8080 80", "udp 5353 53": the guest port defaults to the PS5 port.
    static bool parse(std::string_view text, LinuxPort &port) noexcept;

  private:
    const char *directory_, *path_;
    std::array<LinuxPort, limit> ports_{};
    std::size_t count_ = 0;
    bool store() const noexcept;
};
} // namespace term
