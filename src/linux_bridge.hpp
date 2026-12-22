// PS5Term - `ps5` from inside Linux: a few PS5 commands for scripts in the guest.
// GPL-3.0-or-later
//
// The guest has no way in to the PS5 except the shared folder, so that is the channel: the
// guest's `ps5` writes <id>.req (one argument per line) into /data/ps5term/bridge, which it
// sees under /mnt/ps5; the app runs it and writes <id>.out and then <id>.status. Only the
// commands in `allowed` run: read-only facts and the notification. Never the whole built-in
// shell, which could reach files that the /mnt/ps5 choice in Settings keeps from Linux.
#pragma once
#include "builtin_shell.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
namespace term
{
class LinuxBridge
{
  public:
    explicit LinuxBridge(const char *directory = "/data/ps5term/bridge") noexcept
        : directory_(directory)
    {
    }
    // Call every frame while Linux runs: looks for requests a few times a second and moves
    // the one being answered along. Never blocks on a command.
    void tick(std::uint64_t now) noexcept;
    // Linux stopped: forget the request in hand and remove what is left in the folder.
    void stop() noexcept;
    static constexpr std::string_view allowed = "notify temps df games sysinfo uptime free";
    static constexpr std::size_t max_request = 4096, max_output = 64 * 1024;
    static bool permitted(std::string_view command) noexcept;
    // The request's lines as one shell command line with every argument quoted; false when
    // it is empty, not permitted or does not fit.
    static bool command_line(std::string_view request, char *out, std::size_t capacity) noexcept;

  private:
    const char *directory_;
    BuiltinShell shell_{"/data", false};
    std::uint64_t next_scan_ = 0;
    bool running_ = false, prepared_ = false;
    std::array<char, 64> id_{};
    std::unique_ptr<char[]> output_;
    std::size_t output_size_ = 0;
    bool take_request() noexcept;
    void finish(int status) noexcept;
    void collect() noexcept;
};
} // namespace term
