// PS5Term - Tab completion. GPL-3.0-or-later
#include "completion.hpp"
#include "platform/directory.hpp"
#include <cstring>
#include <memory>
#include <new>
#include <sys/stat.h>
namespace term
{
namespace
{
constexpr std::string_view commands =
    "basename cat cd chmod clear cp date df dirname du echo env export false free games grep "
    "head help hostname id kill linux-port ls mkdir mv notify nproc printf ps pwd qr report rm "
    "rmdir run sha256sum "
    "sleep sort stat sysctl sysinfo tail tee temps top touch true uname uniq unset uptime wc "
    "whoami "
    "xxd";
constexpr std::string_view escaped = " \\'\"$*?;|&<>()`#!";
constexpr std::size_t scan_limit = 4096; // directory entries looked at before giving up

bool printable(std::string_view name) noexcept
{
    for (const char ch : name)
        if (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126)
            return false;
    return true;
}
struct Collector
{
    Completion &out;
    std::string_view prefix;
    std::array<char, 512> common{};
    std::size_t common_size = 0;
    void add(std::string_view name) noexcept
    {
        if (name.size() < prefix.size() || name.substr(0, prefix.size()) != prefix ||
            name.size() >= common.size())
            return;
        if (!out.matches)
        {
            std::memcpy(common.data(), name.data(), name.size());
            common_size = name.size();
        }
        else
        {
            std::size_t same = 0;
            while (same < common_size && same < name.size() && common[same] == name[same])
                ++same;
            common_size = same;
        }
        ++out.matches;
        // The list: as many whole names as fit, then "...".
        const auto need = name.size() + (out.list_size ? 2 : 0);
        if (out.list_size + need + 5 <= out.list.size())
        {
            if (out.list_size)
            {
                out.list[out.list_size++] = ' ';
                out.list[out.list_size++] = ' ';
            }
            std::memcpy(out.list.data() + out.list_size, name.data(), name.size());
            out.list_size += name.size();
        }
        else if (out.list_size + 5 <= out.list.size() &&
                 !(out.list_size >= 3 && out.list[out.list_size - 1] == '.' &&
                   out.list[out.list_size - 2] == '.' && out.list[out.list_size - 3] == '.'))
        {
            std::memcpy(out.list.data() + out.list_size, "  ...", 5);
            out.list_size += 5;
        }
    }
};
// Appends `text` with shell escapes; false when it does not fit.
bool put_escaped(Completion &out, std::string_view text) noexcept
{
    for (const char ch : text)
    {
        const bool escape = escaped.find(ch) != std::string_view::npos;
        if (out.size + (escape ? 2 : 1) > out.text.size())
            return false;
        if (escape)
            out.text[out.size++] = '\\';
        out.text[out.size++] = ch;
    }
    return true;
}
} // namespace
std::string_view shell_command_names() noexcept
{
    return commands;
}
bool complete(std::string_view line, std::size_t cursor, std::string_view directory,
              Completion &out) noexcept
{
    out = {};
    if (cursor > line.size())
        return false;
    // Walk the line up to the cursor: where the current word starts, whether it is the
    // first word of its command, and its text without escapes. Quotes are not completed.
    std::array<char, 512> word{};
    std::size_t word_size = 0, start = 0;
    bool first = true, in_word = false, command_position = true;
    for (std::size_t i = 0; i < cursor; ++i)
    {
        const char ch = line[i];
        if (ch == '\'' || ch == '"')
            return false;
        if (ch == '\\')
        {
            if (i + 1 >= cursor)
                return false; // a dangling escape: nothing sensible to add
            if (!in_word)
            {
                in_word = true;
                start = i;
                word_size = 0;
                command_position = first;
            }
            if (word_size < word.size())
                word[word_size++] = line[++i];
            continue;
        }
        const bool separator = ch == '|' || ch == ';' || ch == '&';
        if (ch == ' ' || separator || ch == '<' || ch == '>')
        {
            if (in_word)
                first = false;
            if (separator)
                first = true; // the next word starts a command
            in_word = false;
            continue;
        }
        if (!in_word)
        {
            in_word = true;
            start = i;
            word_size = 0;
            command_position = first;
        }
        if (word_size == word.size())
            return false;
        word[word_size++] = ch;
    }
    if (!in_word)
    {
        start = cursor;
        word_size = 0;
        command_position = first;
    }
    out.start = start;
    out.end = cursor;
    const std::string_view typed(word.data(), word_size);
    const auto slash = typed.rfind('/');
    Collector collector{out, slash == std::string_view::npos ? typed : typed.substr(slash + 1)};
    std::array<char, 1024> folder{};
    const bool names = command_position && slash == std::string_view::npos;
    if (names)
    {
        if (typed.empty())
            return false; // Tab on an empty line: listing every command helps nobody
        for (std::size_t at = 0; at < commands.size();)
        {
            auto end = commands.find(' ', at);
            if (end == std::string_view::npos)
                end = commands.size();
            collector.add(commands.substr(at, end - at));
            at = end + 1;
        }
    }
    else
    {
        // The folder to list: the word up to its last slash, against the shell's directory.
        const auto head = slash == std::string_view::npos ? std::string_view{}
                                                          : typed.substr(0, slash + 1);
        std::size_t size = 0;
        const auto append = [&](std::string_view part)
        {
            if (size + part.size() >= folder.size())
                return false;
            std::memcpy(folder.data() + size, part.data(), part.size());
            size += part.size();
            return true;
        };
        bool ok = true;
        if (!head.empty() && head[0] == '/')
            ok = append(head);
        else if (!head.empty() && head[0] == '~' && head.size() > 1 && head[1] == '/')
            ok = append("/data") && append(head.substr(1));
        else
            ok = append(directory) && append("/") && append(head);
        if (!ok)
            return false;
        folder[size] = 0;
        std::unique_ptr<platform::DirectoryCursor> cursor_owner(new (std::nothrow)
                                                                    platform::DirectoryCursor);
        if (!cursor_owner || !cursor_owner->open(folder.data()))
            return false;
        std::string_view name;
        const bool hidden = !collector.prefix.empty() && collector.prefix[0] == '.';
        for (std::size_t seen = 0; seen < scan_limit; ++seen)
        {
            if (cursor_owner->next(name) != platform::DirectoryStep::entry)
                break;
            if (name == "." || name == ".." || (!hidden && !name.empty() && name[0] == '.') ||
                !printable(name))
                continue;
            collector.add(name);
        }
        if (!size || folder[size - 1] != '/')
            folder[size++] = '/';
        folder[size] = 0;
    }
    if (!out.matches)
        return false;
    // The replacement: what was typed up to the last slash, then the common start.
    const std::string_view common(collector.common.data(), collector.common_size);
    if (slash != std::string_view::npos && !put_escaped(out, typed.substr(0, slash + 1)))
        return false;
    if (!put_escaped(out, common))
        return false;
    if (out.matches == 1)
    {
        char ending = ' ';
        if (!names)
        {
            // One name: a directory gets a slash to keep going, a file a space.
            const auto length = std::strlen(folder.data());
            if (length + common.size() < folder.size())
            {
                std::memcpy(folder.data() + length, common.data(), common.size());
                folder[length + common.size()] = 0;
                struct stat info;
                if (::stat(folder.data(), &info) == 0 && S_ISDIR(info.st_mode))
                    ending = '/';
            }
        }
        if (out.size == out.text.size())
            return false;
        out.text[out.size++] = ending;
    }
    return true;
}
} // namespace term
