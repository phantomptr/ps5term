// PS5Term - the built-in shell's input line: Tab completion and history search.
// GPL-3.0-or-later
#include "app.hpp"
#include "completion.hpp"
#include <cstring>
namespace term
{
// Tab: finish the command or file name at the cursor. When several fit and nothing more can
// be added, they are listed in the output, as a shell does.
void App::complete_line() noexcept
{
    Completion completion;
    const auto line = editor().text();
    if (!complete(line, editor().cursor(), active_connection().shell_directory(), completion))
        return;
    const std::string_view replacement(completion.text.data(), completion.size);
    if (replacement != line.substr(completion.start, completion.end - completion.start))
    {
        editor().replace(completion.start, completion.end, replacement);
        return;
    }
    if (completion.matches > 1 && completion.list_size)
    {
        model().feed({completion.list.data(), completion.list_size});
        model().feed("\n");
        scroll_ = 0;
    }
}
// Ctrl+R: type part of an earlier line and it appears on the input line; Ctrl+R again goes
// to an older one. Enter runs it, Esc or Ctrl+G puts back what was being typed, and any
// editing key keeps the found line to change it.
void App::begin_history_search() noexcept
{
    if (history_search_)
    {
        history_search_find(history_match_ ? history_match_ - 1 : editor().history_count());
        return;
    }
    const auto draft = editor().text();
    std::memcpy(history_draft_.data(), draft.data(), draft.size());
    history_draft_size_ = draft.size();
    history_query_[0] = 0;
    history_query_size_ = history_match_ = 0;
    history_search_ = true;
}
void App::end_history_search(bool keep) noexcept
{
    if (!history_search_)
        return;
    history_search_ = false;
    if (!keep || !history_match_)
        editor().set({history_draft_.data(), history_draft_size_});
}
// The newest earlier line before index `before` that contains the query.
void App::history_search_find(std::size_t before) noexcept
{
    const std::string_view query(history_query_.data(), history_query_size_);
    for (std::size_t index = before; index-- > 0;)
        if (editor().history_at(index).find(query) != std::string_view::npos)
        {
            history_match_ = index + 1;
            editor().set(editor().history_at(index));
            return;
        }
    // Nothing older: an older-match request stays where it is; a changed query has no match.
    if (before == editor().history_count())
    {
        history_match_ = 0;
        editor().set({history_draft_.data(), history_draft_size_});
    }
}
bool App::history_search_key(Key k, char ch) noexcept
{
    switch (k)
    {
    case Key::character:
        if (history_query_size_ + 1 < history_query_.size())
        {
            history_query_[history_query_size_++] = ch;
            history_query_[history_query_size_] = 0;
            history_search_find(editor().history_count());
        }
        return true;
    case Key::backspace:
        if (history_query_size_)
        {
            history_query_[--history_query_size_] = 0;
            history_search_find(editor().history_count());
        }
        else
            end_history_search(false);
        return true;
    case Key::control:
        if (ch == 'r')
            begin_history_search();
        else if (ch == 'g' || ch == 'c' || ch == '[')
            end_history_search(false);
        else
        {
            end_history_search(true);
            return false;
        }
        return true;
    case Key::escape:
    case Key::interrupt:
        end_history_search(false);
        return true;
    default:
        // Enter runs the found line; arrows, Tab and the rest edit it.
        end_history_search(true);
        return false;
    }
}
} // namespace term
