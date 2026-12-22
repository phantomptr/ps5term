// PS5Term - small things about the console itself: a notification, and the names of the
// titles the app can see. GPL-3.0-or-later. Free space and temperatures are not here: the
// app's sandbox refuses those calls (EPERM on firmware 13.60).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace term::platform
{
// A pop-up on the PS5's screen. False when the system refuses it (or on a host build).
bool notify(std::string_view text) noexcept;

// A title's name from a param.json's text ("titleName": the default language's, which
// comes first in the file). Empty when there is none. JSON escapes are decoded; \u escapes
// outside ASCII become '?'.
std::size_t title_name(std::string_view param_json, char *out, std::size_t capacity) noexcept;
// True for a title id such as PPSA01234 or CUSA12345: four capitals and five digits.
bool title_id(std::string_view name) noexcept;
} // namespace term::platform
