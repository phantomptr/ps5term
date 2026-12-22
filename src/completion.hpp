// PS5Term - Tab completion for the built-in shell's input line. GPL-3.0-or-later
//
// The first word of a command completes to a built-in command name; any other word, or one
// with a slash, completes to a file or directory name. Names the line editor cannot hold
// (bytes outside printable ASCII) are left out.
#pragma once
#include <array>
#include <cstddef>
#include <string_view>
namespace term
{
struct Completion
{
    std::size_t start = 0, end = 0; // the word in the line: [start, end)
    std::array<char, 512> text{};   // what replaces it, with shell escapes
    std::size_t size = 0;
    unsigned matches = 0; // 0: nothing fits; 1: finished; more: `text` is their common start
    // The candidates, for showing when the word cannot be extended: names separated by two
    // spaces, directories with a trailing slash unknown here (no stat per name), "..." if cut.
    std::array<char, 2048> list{};
    std::size_t list_size = 0;
};
// False when there is nothing to complete at the cursor (inside quotes, no match, or the
// replacement would not fit the editor).
bool complete(std::string_view line, std::size_t cursor, std::string_view directory,
              Completion &out) noexcept;
// The built-in shell's command names, separated by spaces (kept beside the completer so a
// test can compare it with what the shell accepts).
std::string_view shell_command_names() noexcept;
} // namespace term
