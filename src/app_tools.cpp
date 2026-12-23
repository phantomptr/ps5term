// PS5Term - the Tools panel. GPL-3.0-or-later
//
// What PS5Term can do beyond typing, one press each: Linux on the PS5's own CPU and what is
// built on it, the installed titles, the help. Opened from the actions menu, the top bar or
// with Ctrl+Shift+P. A tool is a command of the built-in shell: it runs in a console tab that
// is idle (a new tab when none is), and what was typed on the input line stays there.
#include "app.hpp"
#include "app_style.hpp"
#include <sys/stat.h>
namespace term
{
using namespace style;
namespace
{
struct Tool
{
    std::string_view title, about;
    const char *command;
    bool needs_linux;
};
// A switch, not a table: the native converter cannot place pointers in constant data.
Tool tool_at(unsigned row, bool linux_installed) noexcept
{
    switch (row)
    {
    case 0:
        return linux_installed
                   ? Tool{N_("Linux shell"), N_("Alpine Linux on the PS5's own CPU"), "lx", false}
                   : Tool{N_("Install Linux"), N_("Alpine Linux on the PS5's own CPU: about 4 MB"),
                          "lx --install", false};
    case 1:
        return {N_("Terminal in a web browser"),
                N_("Use this console's shell from a computer or phone"), "web", true};
    case 2:
        return {N_("Share this folder"), N_("The shell's folder as a network drive"), "share",
                true};
    case 3:
        return {N_("Mosh server"), N_("A connection that survives Wi-Fi drops"), "mosh", true};
    case 4:
        return {N_("Tailscale"), N_("Reach this console through your Tailscale network"),
                "tailscale up", true};
    case 5:
        return {N_("Installed titles"), N_("Every game and app, with its title ID"), "games --all",
                false};
    case 6:
        return {N_("Linux systems"), N_("What is installed and how much space it takes"),
                "lx --list", false};
    case 7:
        return {N_("Report"), N_("App and console facts for a bug report"), "report", false};
    default:
        return {N_("Help"), N_("The built-in shell's commands"), "help", false};
    }
}
constexpr std::uint64_t start_window = 10000000;
} // namespace
void App::open_tools() noexcept
{
    struct stat info;
    tools_linux_ = ::stat(tools_linux_path_, &info) == 0;
    tools_open_ = true;
    menu_open_ = commands_open_ = false;
    output_selection_ = false;
    tools_focus_ = 0;
    tools_notice_ = "";
}
void App::tools_activate(unsigned row) noexcept
{
    if (row >= ui::tools_rows)
        return;
    const auto tool = tool_at(row, tools_linux_);
    if (tool.needs_linux && !tools_linux_)
    {
        tools_notice_ = N_("Install Linux first: it is the first tool in this list");
        return;
    }
    // The tab in front if it is idle, else another idle console tab, else a new one.
    unsigned target = active_tab_;
    for (unsigned i = 0; i <= tabs_.size() && !connection_at(target).shell_idle(); ++i)
        if (!i || tabs_[i - 1])
            target = connection_at(i).shell_idle() ? i : target;
    if (connection_at(target).shell_idle())
        switch_tab(target);
    else if (!new_tab(true))
    {
        tools_notice_ = tab_notice_;
        return;
    }
    tools_open_ = false;
    tab_notice_ = ""; // New tab's hint is about something else.
    tools_command_ = tool.command;
    tools_tab_ = active_tab_;
    tools_until_ = now_ + start_window;
}
// Runs the chosen tool once its tab's shell is ready (at once, unless the tab is new).
void App::tick_tools() noexcept
{
    if (!tools_command_)
        return;
    if (active_tab_ != tools_tab_ || now_ >= tools_until_)
    {
        tools_command_ = nullptr; // Another tab was chosen, or the shell did not start.
        return;
    }
    if (!active_connection().shell_idle() || !active_connection().submit(tools_command_))
        return;
    model().feed(tools_command_);
    model().feed("\n");
    tools_command_ = nullptr;
    scroll_ = 0;
}
void App::tools_key(Key k, char ch) noexcept
{
    constexpr auto rows = static_cast<unsigned>(ui::tools_rows);
    focus_visible_ = true;
    if (k == Key::escape)
        tools_open_ = false;
    else if (k == Key::up || k == Key::backtab)
        tools_focus_ = (tools_focus_ + rows - 1) % rows;
    else if (k == Key::down || k == Key::tab)
        tools_focus_ = (tools_focus_ + 1) % rows;
    else if (k == Key::enter || (k == Key::character && ch == ' '))
        tools_activate(tools_focus_);
    else if (k == Key::character && ch >= '1' && ch <= '9')
        tools_activate(static_cast<unsigned>(ch - '1'));
    // The panel owns input; nothing reaches the shell underneath.
}
void App::tools_controller(std::uint32_t p) noexcept
{
    if (p & 0x2000)
        tools_open_ = false;
    if (p & 0x0010)
        tools_key(Key::up, 0);
    if (p & 0x0040)
        tools_key(Key::down, 0);
    if (p & 0x4000)
        tools_activate(tools_focus_);
}
void App::tools_click() noexcept
{
    const int x = pointer_.x, y = pointer_.y;
    if (!ui::tools_panel.contains(x, y))
    {
        tools_open_ = false; // A click outside closes, like a menu.
        return;
    }
    for (unsigned row = 0; row < ui::tools_rows; ++row)
        if (ui::tools_row(row).contains(x, y))
        {
            tools_focus_ = row;
            tools_activate(row);
            return;
        }
}
void App::draw_tools(ps5::demo::Canvas &c) noexcept
{
    const auto &panel = ui::tools_panel;
    c.rectangle(to_unsigned(panel.x), to_unsigned(panel.y), to_unsigned(panel.w),
                to_unsigned(panel.h), edge);
    c.rectangle(to_unsigned(panel.x + 2), to_unsigned(panel.y + 2), to_unsigned(panel.w - 4),
                to_unsigned(panel.h - 4), surface);
    c.text(to_unsigned(panel.x + 24), to_unsigned(panel.y + 20), tr("TOOLS"), 2, text);
    const bool pointing = pointer_shown_.alpha(now_) != 0;
    for (unsigned row = 0; row < ui::tools_rows; ++row)
    {
        const auto r = ui::tools_row(row);
        const auto tool = tool_at(row, tools_linux_);
        const bool usable = !tool.needs_linux || tools_linux_;
        if (pointing ? r.contains(pointer_.x, pointer_.y) : row == tools_focus_)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h),
                        hover_bg);
        if (!pointing && row == tools_focus_)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), 4, to_unsigned(r.h), cyan);
        const char number[] = {static_cast<char>('1' + row), 0};
        c.text(to_unsigned(r.x + 16), to_unsigned(r.y + 8), number, 2, muted);
        c.text(to_unsigned(r.x + 64), to_unsigned(r.y + 8), tr(tool.title), 2,
               usable ? text : muted);
        c.text(to_unsigned(r.x + 64), to_unsigned(r.y + 34), tr(tool.about), 1, muted);
        // The command itself, so the list also teaches what to type.
        c.text(to_unsigned(r.x + r.w - 280), to_unsigned(r.y + 8),
               usable ? std::string_view(tool.command) : tr("Needs Linux"), 2,
               usable ? cyan : amber);
    }
    const unsigned foot = to_unsigned(panel.y + panel.h - 60);
    c.text(to_unsigned(panel.x + 24), foot,
           *tools_notice_ ? hint(tools_notice_, false)
                          : tr("Runs in a console tab. Ctrl+C or L2+Circle stops it."),
           2, *tools_notice_ ? amber : muted);
    c.text(to_unsigned(panel.x + 24), foot + 30,
           pick(hint(N_("Up / Down: choose   Enter: use   Esc: close   Ctrl+Shift+P: this list"),
                     false),
                tr("Click a command to use it; right-click closes"),
                tr("D-pad: choose   Cross: use   Circle: close")),
           1, muted);
}
} // namespace term
