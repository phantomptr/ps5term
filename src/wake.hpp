// PS5Term - notices that the console was in rest mode. GPL-3.0-or-later.
//
// After a wake the app goes on where it stopped, but its listening sockets are dead and say
// nothing about it. The clocks tell: in rest mode the monotonic one stands still on some
// consoles (the time of day then runs ahead of it) and jumps on others (seen on 13.60).
#pragma once
#include <cstdint>
namespace term
{
class Wake
{
  public:
    // Both in microseconds, once per tick. True once after a rest, and also when the time of
    // day was set: whoever asks must be able to do its work once too often.
    bool noticed(std::uint64_t monotonic, std::uint64_t time_of_day) noexcept
    {
        const auto ahead = static_cast<std::int64_t>(time_of_day - monotonic);
        const auto moved = ahead > ahead_ ? ahead - ahead_ : ahead_ - ahead;
        const bool result = last_ && (monotonic - last_ > pause || moved > pause);
        last_ = monotonic;
        ahead_ = ahead;
        return result;
    }

  private:
    static constexpr std::int64_t pause = 3000000;
    std::uint64_t last_ = 0;
    std::int64_t ahead_ = 0;
};
} // namespace term
