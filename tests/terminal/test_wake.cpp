// PS5Term - noticing rest mode by the clocks. GPL-3.0-or-later
#include "wake.hpp"
#include <cassert>
int main()
{
    constexpr std::uint64_t second = 1000000, day = 1700000000 * second;
    {
        term::Wake wake; // the monotonic clock stood still, an hour went by
        assert(!wake.noticed(100 * second, day));
        assert(!wake.noticed(100 * second + 16000, day + 16000));
        assert(wake.noticed(100 * second + 32000, day + 3600 * second));
        assert(!wake.noticed(100 * second + 48000, day + 3600 * second + 16000)); // once
    }
    {
        term::Wake wake; // both clocks went on
        assert(!wake.noticed(100 * second, day));
        assert(wake.noticed(3700 * second, day + 3600 * second));
        assert(!wake.noticed(3700 * second + 16000, day + 3600 * second + 16000));
    }
    {
        term::Wake wake; // the time of day set back; a slow frame; small corrections
        assert(!wake.noticed(100 * second, day));
        assert(wake.noticed(100 * second + 16000, day - 60 * second));
        assert(!wake.noticed(102 * second, day - 58 * second));
        assert(!wake.noticed(102 * second + 16000, day - 57 * second));
    }
}
