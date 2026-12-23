// PS5Term - the saved commands list. GPL-3.0-or-later
//
// A panel over the terminal, opened from the actions menu (L3, right-click, Shift+F10) or
// with Ctrl+Shift+M. Choosing a command puts it on the input line (the built-in shell) or
// types it into the program (Linux) without running it: the user still presses Enter.
#include "app.hpp"
#include "app_style.hpp"
namespace term
{
using namespace style;
namespace
{
constexpr std::uint64_t confirm_window = 5000000;
}
void App::open_commands() noexcept
{
    commands_.load();
    commands_open_ = true;
    menu_open_ = false;
    output_selection_ = false;
    commands_focus_ = commands_.count() ? 1 : 0;
    commands_armed_ = 0;
    commands_notice_ = "";
    commands_problem_ = false;
}
std::string_view App::commands_source() const noexcept
{
    if (!active_connection().native() && !editor().text().empty())
        return editor().text();
    return clipboard_.text();
}
void App::commands_activate(unsigned row) noexcept
{
    commands_armed_ = 0;
    if (row > commands_.count())
        return;
    if (row)
    {
        commands_open_ = false;
        insert_text(commands_.at(row - 1));
        return;
    }
    using Added = SavedCommands::Added;
    const auto source = commands_source();
    if (source.empty())
    {
        commands_notice_ = trc("Nothing to save: type a line or copy text first");
        commands_problem_ = true;
        return;
    }
    const auto added = commands_.add(source);
    commands_problem_ = added != Added::saved && added != Added::duplicate;
    commands_notice_ = added == Added::saved       ? trc("Saved")
                       : added == Added::duplicate ? trc("Already in the list")
                       : added == Added::full      ? trc("The list is full: remove a command first")
                       : added == Added::unusable  ? trc("Too long to save: 240 characters at most")
                                                   : trc("Cannot save in /data/ps5term");
    if (added == Added::saved)
        commands_focus_ = static_cast<unsigned>(commands_.count());
}
void App::commands_remove(unsigned row) noexcept
{
    if (!row || row > commands_.count())
        return;
    if (commands_armed_ != row || now_ >= commands_armed_until_)
    {
        commands_armed_ = row;
        commands_armed_until_ = now_ + confirm_window;
        commands_notice_ = trc("Remove again to delete this command");
        commands_problem_ = false;
        return;
    }
    commands_armed_ = 0;
    const bool removed = commands_.remove(row - 1);
    commands_notice_ = removed ? trc("Removed") : trc("Cannot save in /data/ps5term");
    commands_problem_ = !removed;
    if (commands_focus_ > commands_.count())
        commands_focus_ = static_cast<unsigned>(commands_.count());
}
void App::commands_key(Key k, char ch) noexcept
{
    const auto rows = static_cast<unsigned>(commands_.count()) + 1;
    switch (k)
    {
    case Key::escape:
        commands_open_ = false;
        break;
    case Key::up:
    case Key::backtab:
        commands_focus_ = (commands_focus_ + rows - 1) % rows;
        break;
    case Key::down:
    case Key::tab:
        commands_focus_ = (commands_focus_ + 1) % rows;
        break;
    case Key::enter:
        commands_activate(commands_focus_);
        break;
    case Key::del:
    case Key::backspace:
        commands_remove(commands_focus_);
        break;
    case Key::character:
        if (ch == ' ')
            commands_activate(commands_focus_);
        else if (ch >= '1' && ch <= '9' && static_cast<unsigned>(ch - '0') < rows)
            commands_activate(static_cast<unsigned>(ch - '0')); // 1-9 use that command
        break;
    default:
        break; // The list owns input; nothing reaches the shell underneath.
    }
    focus_visible_ = true;
}
void App::commands_controller(std::uint32_t p) noexcept
{
    if (p & 0x2000)
        commands_open_ = false;
    if (p & 0x0010)
        commands_key(Key::up, 0);
    if (p & 0x0040)
        commands_key(Key::down, 0);
    if (p & 0x4000)
        commands_activate(commands_focus_);
    if (p & 0x8000)
        commands_remove(commands_focus_);
    focus_visible_ = true;
}
void App::commands_click() noexcept
{
    const int x = pointer_.x, y = pointer_.y;
    if (!ui::commands_panel.contains(x, y))
    {
        commands_open_ = false; // A click outside closes, like a menu.
        return;
    }
    for (unsigned row = 0; row <= commands_.count(); ++row)
    {
        if (!ui::commands_row(row).contains(x, y))
            continue;
        commands_focus_ = row;
        if (row && ui::commands_remove(row).contains(x, y))
            commands_remove(row);
        else
            commands_activate(row);
        return;
    }
}
void App::draw_commands(ps5::demo::Canvas &c) noexcept
{
    const auto &panel = ui::commands_panel;
    c.rectangle(to_unsigned(panel.x), to_unsigned(panel.y), to_unsigned(panel.w),
                to_unsigned(panel.h), edge);
    c.rectangle(to_unsigned(panel.x + 2), to_unsigned(panel.y + 2), to_unsigned(panel.w - 4),
                to_unsigned(panel.h - 4), surface);
    c.text(to_unsigned(panel.x + 24), to_unsigned(panel.y + 20), tr("SAVED COMMANDS"), 2, text);
    const bool pointing = pointer_shown_.alpha(now_) != 0;
    const bool armed = commands_armed_ && now_ < commands_armed_until_;
    const auto rows = static_cast<unsigned>(commands_.count()) + 1;
    for (unsigned row = 0; row < rows; ++row)
    {
        const auto r = ui::commands_row(row);
        const bool lit = pointing ? r.contains(pointer_.x, pointer_.y) : row == commands_focus_;
        if (lit)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h),
                        hover_bg);
        if (!pointing && row == commands_focus_)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), 4, to_unsigned(r.h), cyan);
        const unsigned ty = to_unsigned(r.y + 8);
        if (!row)
        {
            const bool typed = !active_connection().native() && !editor().text().empty();
            const bool any = !commands_source().empty();
            c.text(to_unsigned(r.x + 16), ty,
                   typed ? tr("+ Save the typed line")
                   : any ? tr("+ Save the copied text")
                         : tr("+ Save: type a line or copy text first"),
                   2, any ? cyan : muted);
            continue;
        }
        char number[8];
        std::snprintf(number, sizeof number, "%u", row);
        c.text(to_unsigned(r.x + 16), ty, number, 2, muted);
        // 92 cells of the command; the rest is cut with "..." so Remove keeps its place.
        const auto command = commands_.at(row - 1);
        constexpr std::size_t room = 92;
        c.text(to_unsigned(r.x + 64), ty,
               command.size() > room ? command.substr(0, room - 3) : command, 2, text);
        if (command.size() > room)
            c.text(to_unsigned(r.x + 64 + static_cast<int>(room - 3) * 10), ty, "...", 2, muted);
        const auto remove = ui::commands_remove(row);
        const bool waiting = armed && commands_armed_ == row;
        if (lit || waiting)
            c.text(to_unsigned(remove.x + 16), ty,
                   waiting ? tr("Remove?")
                           : pick(tr("Remove (Del)"), tr("Remove"), tr("Remove (Square)")),
                   2, waiting ? amber : muted);
    }
    const unsigned foot = to_unsigned(panel.y + panel.h - 64);
    if (*commands_notice_)
        c.text(to_unsigned(panel.x + 24), foot, commands_notice_, 2,
               commands_problem_ ? red
               : armed           ? amber
                                 : cyan);
    else
        c.text(to_unsigned(panel.x + 24), foot,
               tr("Choosing a command types it for you; press Enter to run it."), 2, muted);
    c.text(to_unsigned(panel.x + 24), foot + 32,
           pick(hint(N_("Up / Down: choose   Enter: use   Delete: remove   Esc: close   "
                        "Ctrl+Shift+M: this list"),
                     false),
                tr("Click a command to use it; right-click closes"),
                tr("D-pad: choose   Cross: use   Square: remove   Circle: close")),
           1, muted);
}
} // namespace term
