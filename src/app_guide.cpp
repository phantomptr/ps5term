// PS5Term - the Guide. GPL-3.0-or-later
//
// What to do with this app, for someone who has never used a terminal: topics on the left,
// the chosen one on the right, with buttons that do the thing instead of only explaining it.
// It opens by itself the first time PS5Term runs, and any time from the top bar, the actions
// menu or F1.
#include "app.hpp"
#include "app_style.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace term
{
using namespace style;
namespace
{
enum Topic : unsigned
{
    start,
    controls,
    commands,
    linux_systems,
    computer,
    trouble
};
constexpr unsigned topics = ui::guide_topics;
constexpr std::string_view topic_name(unsigned topic) noexcept
{
    switch (topic)
    {
    case start:
        return N_("Start here");
    case controls:
        return N_("Controls");
    case commands:
        return N_("First commands");
    case linux_systems:
        return N_("Linux");
    case computer:
        return N_("From a computer");
    default:
        return N_("If something goes wrong");
    }
}
constexpr Icon topic_icon(unsigned topic) noexcept
{
    switch (topic)
    {
    case start:
        return Icon::guide;
    case controls:
        return Icon::pad;
    case commands:
        return Icon::prompt;
    case linux_systems:
        return Icon::linux;
    case computer:
        return Icon::computer;
    default:
        return Icon::warning;
    }
}
// The commands worth knowing first. Choosing one types it on the input line.
constexpr unsigned first_commands = 8;
struct Command
{
    std::string_view command, about;
};
constexpr Command command_at(unsigned index) noexcept
{
    switch (index)
    {
    case 0:
        return {"ls", N_("Show the files in this folder")};
    case 1:
        return {"cd /data/homebrew", N_("Go to another folder")};
    case 2:
        return {"cat FILE", N_("Show what is in a text file")};
    case 3:
        return {"cp FILE COPY", N_("Copy a file; mv moves it, rm deletes it")};
    case 4:
        return {"games", N_("List your homebrew and games")};
    case 5:
        return {"sysinfo", N_("Facts about this PS5")};
    case 6:
        return {"clear", N_("Empty the screen")};
    default:
        return {"help", N_("Every command, by topic")};
    }
}
constexpr unsigned problems = 5;
struct Problem
{
    std::string_view what, fix;
};
constexpr Problem problem_at(unsigned index) noexcept
{
    switch (index)
    {
    case 0:
        return {N_("A command does not stop"), N_("Press L2 and Circle together, or Ctrl+C.")};
    case 1:
        return {N_("It says the ELF loader is missing"),
                N_("Start your ELF loader (port 9021) and try again. The built-in Linux works "
                   "without it.")};
    case 2:
        return {N_("The text is too small"), N_("Settings, Text: choose medium or large.")};
    case 3:
        return {N_("The shell does not answer"), N_("Press Restart shell at the top.")};
    default:
        return {N_("My computer cannot connect"),
                N_("SSH must be on, and both must be on the same network.")};
    }
}
} // namespace
unsigned App::guide_actions(unsigned topic) const noexcept
{
    return topic == start           ? 5
           : topic == commands      ? first_commands
           : topic == linux_systems ? 2
           : topic == computer      ? 1
           : topic == trouble       ? 1
                                    : 0;
}
ui::Rect App::guide_action_rect(unsigned topic, unsigned action) const noexcept
{
    const int row = static_cast<int>(action);
    return topic == start           ? ui::Rect{572, 300 + row * 108, 1236, 96}
           : topic == commands      ? ui::Rect{572, 240 + row * 74, 1236, 64}
           : topic == linux_systems ? ui::Rect{596 + row * 626, 692, 560, 60}
           : topic == computer      ? ui::Rect{572, 760, 560, 60}
                                    : ui::Rect{572, 830, 560, 60};
}
// The first run ever: nothing is there yet, so making the mark succeeds. Without a place to
// keep it, the Guide does not open by itself (it would every time).
void App::welcome_guide() noexcept
{
    char path[256];
    struct stat info;
    std::snprintf(path, sizeof path, "%s/guide.seen", guide_directory_);
    if (::stat(guide_directory_, &info) != 0)
        return;
    const int mark = ::open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (mark < 0)
        return;
    (void)::close(mark);
    open_guide();
    guide_item_ = 1;
}
void App::open_guide() noexcept
{
    close_search();
    guide_open_ = true;
    menu_open_ = commands_open_ = tools_open_ = keyboard_ = false;
    output_selection_ = false;
    guide_topic_ = start;
    guide_item_ = 0;
    struct stat info;
    tools_linux_ = ::stat(tools_linux_path_, &info) == 0;
}
void App::guide_activate(unsigned topic, unsigned action) noexcept
{
    const auto run = [this](const char *command)
    {
        guide_open_ = false;
        run_tool(command);
    };
    if (topic == start)
        switch (action)
        {
        case 0:
            run("ls -alh /data");
            return;
        case 1:
            guide_topic_ = linux_systems;
            guide_item_ = 1;
            return;
        case 2:
            guide_topic_ = computer;
            guide_item_ = 1;
            return;
        case 3:
            guide_topic_ = controls;
            guide_item_ = 0;
            return;
        default:
            guide_open_ = false;
            keyboard_ = last_input_ == InputKind::controller; // Ready to type.
            sync_terminal_size();
            return;
        }
    if (topic == commands)
    {
        guide_open_ = false;
        // Typed, not run: some need a name filled in, and Enter is the part to learn.
        if (!active_connection().native())
            insert_text(command_at(action).command);
        return;
    }
    if (topic == linux_systems)
    {
        if (action == 0)
            run(tools_linux_ ? "lx" : "lx --install");
        else
        {
            guide_open_ = false;
            open_settings();
            settings_focus_ = 6; // Start Linux
        }
        return;
    }
    if (topic == computer)
    {
        guide_open_ = false;
        open_settings(); // It starts on the SSH switch.
        return;
    }
    if (topic == trouble)
        run("report");
}
void App::guide_key(Key k, char ch) noexcept
{
    focus_visible_ = true;
    const unsigned actions = guide_actions(guide_topic_);
    if (k == Key::escape || k == Key::backspace)
    {
        if (guide_item_ && k == Key::backspace)
            guide_item_ = 0;
        else
            guide_open_ = false;
    }
    else if (k == Key::function)
        guide_open_ = false;
    else if (k == Key::left)
        guide_item_ = 0;
    else if (k == Key::right)
        guide_item_ = guide_item_ ? guide_item_ : (actions ? 1 : 0);
    else if (k == Key::up || k == Key::backtab || k == Key::down || k == Key::tab)
    {
        const bool back = k == Key::up || k == Key::backtab;
        if (guide_item_ && actions)
            guide_item_ = 1 + (guide_item_ - 1 + (back ? actions - 1 : 1U)) % actions;
        else
            guide_topic_ = (guide_topic_ + (back ? topics - 1 : 1U)) % topics;
    }
    else if (k == Key::enter || (k == Key::character && ch == ' '))
    {
        if (guide_item_)
            guide_activate(guide_topic_, guide_item_ - 1);
        else if (actions)
            guide_item_ = 1;
    }
}
void App::guide_controller(std::uint32_t p) noexcept
{
    if (p & 0x2000) // Circle: back to the topics, then out.
        guide_key(guide_item_ && guide_topic_ != start ? Key::backspace : Key::escape, 0);
    else if (p & 0x4000)
        guide_key(Key::enter, 0);
    else if (p & 0x0010)
        guide_key(Key::up, 0);
    else if (p & 0x0040)
        guide_key(Key::down, 0);
    else if (p & 0x0080)
        guide_key(Key::left, 0);
    else if (p & 0x0020)
        guide_key(Key::right, 0);
}
void App::guide_click() noexcept
{
    const int x = pointer_.x, y = pointer_.y;
    focus_visible_ = false;
    if (ui::guide_close.contains(x, y))
    {
        guide_open_ = false;
        return;
    }
    for (unsigned topic = 0; topic < topics; ++topic)
        if (ui::guide_topic(topic).contains(x, y))
        {
            guide_topic_ = topic;
            guide_item_ = 0;
            return;
        }
    for (unsigned action = 0; action < guide_actions(guide_topic_); ++action)
        if (guide_action_rect(guide_topic_, action).contains(x, y))
        {
            guide_activate(guide_topic_, action);
            return;
        }
}
void App::draw_guide(ps5::demo::Canvas &c) noexcept
{
    backdrop(c);
    title_bar(c, tr("Guide"));
    const bool pointing = pointer_shown_.alpha(now_) != 0;
    const auto look = [&](const ui::Rect &r, unsigned item, Icon icon)
    {
        ButtonLook out;
        out.icon = icon;
        out.lit = pointing ? hover(r) : guide_item_ == item;
        out.ring = !pointing && guide_item_ == item;
        return out;
    };
    draw_button(c, ui::guide_close.x, ui::guide_close.y, ui::guide_close.w, ui::guide_close.h,
                tr("Close"), text,
                {.icon = Icon::close, .lit = pointing && hover(ui::guide_close)});
    card(c, 64, 108, 460, 868);
    card(c, 540, 108, 1316, 868);
    for (unsigned topic = 0; topic < topics; ++topic)
    {
        const auto r = ui::guide_topic(topic);
        const bool here = topic == guide_topic_;
        const auto label = tr(topic_name(topic));
        if (here || (pointing && hover(r)))
            c.rounded(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h), 12,
                      here ? hover_bg : raised);
        if (here)
            c.rounded(to_unsigned(r.x), to_unsigned(r.y + 14), 5, to_unsigned(r.h - 28), 2, cyan);
        if (here && !guide_item_ && !pointing)
            c.outline(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h), 12, 2,
                      cyan);
        draw_icon(c, topic_icon(topic), to_unsigned(r.x + 22), to_unsigned(r.y + 22),
                  here ? cyan : muted);
        c.text(to_unsigned(r.x + 62), to_unsigned(r.y + 22), label, fitting(label, r.w - 78),
               here ? text : muted);
    }
    // A paragraph line of the right side, as large as fits.
    const auto say = [&](int y, std::string_view words, Color color)
    { c.text(572, to_unsigned(y), words, fitting(words, 1252), color); };
    const auto button = [&](unsigned action, std::string_view label, Icon icon, bool main)
    {
        const auto r = guide_action_rect(guide_topic_, action);
        auto how = look(r, action + 1, icon);
        how.on = main;
        draw_button(c, r.x, r.y, r.w, r.h, label, text, how);
    };
    switch (guide_topic_)
    {
    case start:
    {
        c.text(572, 140, tr("Welcome to PS5Term"), 3, text);
        say(184, tr("Type commands on your PS5, run Linux on it, and connect from your computer."),
            muted);
        say(244, tr("What would you like to do?"), cyan);
        struct Choice
        {
            std::string_view title, about;
            Icon icon;
        };
        const Choice choices[] = {
            {tr("Look at the PS5's files"), tr("Lists the /data folder: your first command"),
             Icon::folder},
            {tr("Use Linux"), tr("Two ways, and which one to choose"), Icon::linux},
            {tr("Connect from a computer or phone"), tr("Commands and files over your network"),
             Icon::computer},
            {tr("Learn the controls"), tr("What each button and key does"), Icon::pad},
            {tr("Start typing"), tr("Closes this guide; it is always at the top of the screen"),
             Icon::prompt}};
        for (unsigned i = 0; i < 5; ++i)
        {
            const auto r = guide_action_rect(start, i);
            const auto how = look(r, i + 1, Icon::none);
            draw_button(c, r.x, r.y, r.w, r.h, "", text, how);
            c.rounded(to_unsigned(r.x + 20), to_unsigned(r.y + 20), 56, 56, 14,
                      blend(how.lit ? hover_bg : raised, cyan, 50));
            draw_icon(c, choices[i].icon, to_unsigned(r.x + 36), to_unsigned(r.y + 36), cyan);
            c.text(to_unsigned(r.x + 100), to_unsigned(r.y + 18), choices[i].title,
                   fitting(choices[i].title, r.w - 130), text);
            c.text(to_unsigned(r.x + 100), to_unsigned(r.y + 54), choices[i].about,
                   fitting(choices[i].about, r.w - 130, 2), muted);
        }
        break;
    }
    case controls:
    {
        using Role = KeyBindings::Role;
        using Action = KeyBindings::Action;
        c.text(572, 140, tr("Controller"), 3, text);
        c.text(1212, 140, tr("Keyboard"), 3, text);
        const auto button_of = [&](Role role)
        { return KeyBindings::button_name(keys_.button(role)); };
        const KeyHint pad[] = {{button_of(Role::keyboard), tr("Open or close the keyboard")},
                               {"D-pad", tr("Choose a key; scroll when it is closed")},
                               {"Cross", tr("Type the chosen key")},
                               {button_of(Role::run), tr("Run what you typed")},
                               {button_of(Role::erase), tr("Delete a character")},
                               {button_of(Role::earlier), tr("Earlier line")},
                               {"L2+Circle", tr("Stop the running command")},
                               {button_of(Role::menu), tr("Actions menu")},
                               {"Options", tr("Settings")}};
        int y = 200;
        for (const auto &line : pad)
        {
            keycap(c, 572, y, line.key);
            c.text(708, to_unsigned(y + 4), line.label, fitting(line.label, 470), muted);
            y += 58;
        }
        char names[4][KeyBindings::name_size];
        const auto chord = [&](Action action, unsigned slot)
        { return KeyBindings::name(keys_.chord(action), names[slot]); };
        const KeyHint keys[] = {{"Enter", tr("Run what you typed")},
                                {"Tab", tr("Finish a name for you")},
                                {"Up", tr("Earlier line")},
                                {"Ctrl+C", tr("Stop the running command")},
                                {chord(Action::menu, 0), tr("Actions menu")},
                                {chord(Action::settings, 1), tr("Settings")},
                                {chord(Action::copy, 2), tr("Copy")},
                                {chord(Action::paste, 3), tr("Paste")},
                                {"F1", tr("This guide")}};
        y = 200;
        for (const auto &line : keys)
        {
            keycap(c, 1212, y, line.key);
            c.text(1412, to_unsigned(y + 4), line.label, fitting(line.label, 420), muted);
            y += 58;
        }
        c.rectangle(572, 742, 1252, 1, edge);
        say(768, tr("Mouse"), text);
        say(808,
            tr("Click any button. Drag to select, right-click for the menu, middle-click to "
               "paste."),
            muted);
        say(872, tr("You can change most of these: Settings, Keys and buttons."), muted);
        break;
    }
    case commands:
        c.text(572, 140, tr("First commands"), 3, text);
        say(188,
            tr("Type one and press Enter (R2 on the controller). Choose one here to have it "
               "typed for you."),
            muted);
        for (unsigned i = 0; i < first_commands; ++i)
        {
            const auto r = guide_action_rect(commands, i);
            const auto item = command_at(i);
            draw_button(c, r.x, r.y, r.w, r.h, item.command, cyan, look(r, i + 1, Icon::none));
            const auto about = tr(item.about);
            c.text(to_unsigned(r.x + 340), to_unsigned(r.y + 20), about, fitting(about, 870), text);
        }
        say(868, tr("Tab finishes a name for you. Earlier lines are on L1 or the Up key."), muted);
        say(912, tr("Careful with rm: what it deletes is gone."), amber);
        break;
    case linux_systems:
    {
        c.text(572, 140, tr("Two kinds of Linux"), 3, text);
        say(188, tr("Start with the first one if you use an ELF loader. If not, take the second."),
            muted);
        for (int side = 0; side < 2; ++side)
        {
            const int x = 572 + side * 626;
            c.rounded(to_unsigned(x), 244, 608, 540, 16, blend(surface, raised, 90));
            c.outline(to_unsigned(x), 244, 608, 540, 16, 1, edge);
            const auto title = side ? tr("Built-in Linux") : tr("Linux on the PS5's processor");
            draw_icon(c, side ? Icon::computer : Icon::linux, to_unsigned(x + 24), 272, cyan);
            c.text(to_unsigned(x + 62), 272, title, fitting(title, 520), text);
            const std::string_view lines[] = {
                side ? tr("Works right away, nothing else needed") : tr("Fast: runs at full speed"),
                side ? tr("Slower: good for a quick job") : tr("Alpine, Ubuntu, Debian or Fedora"),
                side ? tr("Has curl, nano, tmux and htop") : tr("Thousands of programs to install"),
                side ? tr("Open it from your computer over SSH")
                     : tr("Needs an ELF loader on port 9021"),
                side ? tr("Keeps the files in /mnt/data") : tr("Opened with the command lx")};
            int y = 340;
            for (const auto line : lines)
            {
                c.circle(to_unsigned(x + 34), to_unsigned(y + 12), 4, cyan);
                c.text(to_unsigned(x + 56), to_unsigned(y), line, fitting(line, 536), muted);
                y += 60;
            }
        }
        button(0, tools_linux_ ? tr("Open it") : tr("Install it (about 4 MB)"), Icon::linux, true);
        button(1, tr("Start it in Settings"), Icon::settings, false);
        say(824, tr("To leave: type exit in the fast one, poweroff in the built-in one."), muted);
        break;
    }
    case computer:
    {
        c.text(572, 140, tr("Connect from a computer or phone"), 3, text);
        say(188, tr("Use PS5Term from another screen, and copy files both ways."), muted);
        const std::string_view steps[] = {
            tr("Turn on SSH in Settings."),
            tr("On the computer, open a terminal and type the command Settings shows."),
            tr("Enter the password from Settings."),
            tr("On a phone, scan the code in Settings with an SSH app.")};
        int y = 256;
        char number[] = "1";
        for (const auto step : steps)
        {
            c.circle(596, to_unsigned(y + 22), 22, blend(surface, cyan, 60));
            c.text(590, to_unsigned(y + 10), number, 4, cyan);
            c.text(640, to_unsigned(y + 10), step, fitting(step, 1180), text);
            ++number[0];
            y += 76;
        }
        say(588,
            tr("For files, use any SFTP program with the same address and password, port 2222."),
            muted);
        say(632,
            tr("Anyone with the password can use this console: only turn SSH on in a network "
               "you trust."),
            amber);
        button(0, tr("Open Settings"), Icon::settings, true);
        break;
    }
    default:
        c.text(572, 140, tr("If something goes wrong"), 3, text);
        for (unsigned i = 0; i < problems; ++i)
        {
            const auto item = problem_at(i);
            const int y = 200 + static_cast<int>(i) * 100;
            const auto what = tr(item.what), fix = tr(item.fix);
            say(y, what, text);
            c.text(572, to_unsigned(y + 36), fix, fitting(fix, 1252), muted);
        }
        c.rectangle(572, 712, 1252, 1, edge);
        say(736, tr("Still stuck? Run report and send what it shows, with your question, to"),
            text);
        say(776, "discord.gg/fzK3xddtrM", cyan);
        button(0, tr("Run report"), Icon::prompt, true);
        break;
    }
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 1004,
                  {{"D-pad", tr("Choose")}, {"Cross", tr("Open")}, {"Circle", tr("Back")}});
    else if (last_input_ == InputKind::keyboard)
        key_hints(
            c, 84, 1004,
            {{"Up", ""}, {"Down", tr("Choose")}, {"Enter", tr("Open")}, {"Esc", tr("Close")}});
    else
        key_hints(c, 84, 1004, {{"", tr("Click a topic on the left")}});
}
} // namespace term
