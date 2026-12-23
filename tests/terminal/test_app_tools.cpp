// PS5Term - the Tools panel, with the built-in shell behind it. GPL-3.0-or-later
#include "app.hpp"
#include "fake_run_loader.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <unistd.h>
#include <string_view>
namespace term
{
// No console devices here: the app's input, mouse and research ticks do nothing.
void Input::tick(std::uint64_t, KeyHandler) noexcept
{
}
void Research::tick(TerminalModel &, std::uint64_t) noexcept
{
}
void Research::keyboard(std::uint32_t, const std::uint16_t *, int, bool, bool) noexcept
{
}
int Mouse::poll(std::uint64_t, MouseSample *, int) noexcept
{
    return 0;
}
struct AppTest
{
    // Moves the pointer to (x, y) with relative samples, like a real mouse.
    static void move_to(App &app, int x, int y, std::uint32_t buttons, std::uint64_t &now)
    {
        while (app.pointer_.x != x || app.pointer_.y != y)
        {
            MouseSample s;
            s.connected = true;
            s.buttons = buttons;
            s.dx = x - app.pointer_.x;
            s.dy = y - app.pointer_.y;
            app.mouse(s, now += 1000);
        }
    }
    static void button(App &app, std::uint32_t buttons, std::uint64_t &now, int wheel = 0)
    {
        MouseSample s;
        s.connected = true;
        s.buttons = buttons;
        s.wheel = wheel;
        app.mouse(s, now += 1000);
    }
    static void click(App &app, int x, int y, std::uint64_t &now, std::uint32_t which = 1)
    {
        move_to(app, x, y, 0, now);
        button(app, which, now);
        button(app, 0, now);
    }
    // The Tools panel, with each input alone; a tool runs in a console tab that is idle.
    static void tools()
    {
        App app;
        // As on the console: no PTY, so the first tab is the built-in PS5 shell.
        const auto console = [](Connection &connection)
        {
            connection.~Connection();
            new (&connection) Connection(no_pty());
        };
        console(app.connection_);
        app.session_directory_ = "/nonexistent";
        app.tools_linux_path_ = "/nonexistent";
        std::uint64_t now = 10000000;
        const auto run = [&]
        {
            for (int i = 0; i < 40; ++i)
                app.tick(now += 20000);
        };
        run();
        assert(app.connection_.shell_idle());
        // Controller: L3 opens the menu on Tools, Cross opens the panel.
        app.controller(0x0002, 0x0002);
        app.controller(0x4000, 0x4000);
        assert(app.tools_open_ && !app.menu_open_ && app.tools_focus_ == 0);
        app.controller(0x0040, 0x0040);
        app.controller(0x4000, 0x4000); // the browser terminal needs Linux: says so, starts nothing
        assert(app.tools_open_ && *app.tools_notice_ && !app.tools_command_);
        app.controller(0x2000, 0x2000);
        assert(!app.tools_open_);
        // Keyboard: a half-typed line stays; the panel owns the keys; 9 is Help.
        for (const char ch : std::string_view("half typed"))
            app.key(Key::character, ch);
        app.key(Key::tools);
        app.key(Key::character, 'x');
        app.key(Key::up);
        assert(app.tools_focus_ == ui::tools_rows - 1);
        app.key(Key::character, '9');
        assert(!app.tools_open_ && app.tools_command_ && app.open_tabs() == 1);
        run();
        assert(!app.tools_command_ && app.editor_.text() == "half typed");
        assert(screen_has(app.model(), "Everyday:"));
        // Mouse: the top bar's button, a row, outside and right-click close.
        click(app, ui::tools_button.x + 20, ui::tools_button.y + 10, now);
        assert(app.tools_open_);
        const auto row = ui::tools_row(7);
        click(app, row.x + 100, row.y + 10, now);
        assert(!app.tools_open_ && app.tools_command_ == std::string_view("report"));
        run();
        app.key(Key::tools);
        click(app, 100, 500, now);
        assert(!app.tools_open_);
        app.key(Key::tools);
        click(app, 900, 500, now, 2);
        assert(!app.tools_open_ && !app.menu_open_);
        // A busy tab is left alone: the tool gets a tab of its own.
        assert(app.connection_.submit("sleep 30"));
        app.tick(now += 20000);
        assert(!app.connection_.shell_idle());
        app.key(Key::tools);
        app.key(Key::character, '9');
        assert(app.open_tabs() == 2 && app.active_tab_ == 1);
        console(app.tabs_[0]->connection);
        run();
        assert(!app.tools_command_ && screen_has(app.model(), "Everyday:"));
        // The next one uses that idle tab, from wherever it is chosen.
        app.switch_tab(0);
        app.key(Key::tools);
        app.key(Key::character, '9');
        assert(app.open_tabs() == 2 && app.active_tab_ == 1);
        run();
        // Settings closes the panel; the saved commands list replaces it.
        app.key(Key::tools);
        app.key(Key::settings);
        assert(app.settings_open_ && !app.tools_open_);
        app.key(Key::escape);
        app.key(Key::tools);
        app.key(Key::saved_commands);
        assert(app.commands_open_ && !app.tools_open_);
        app.key(Key::escape);
        // Changing tabs before a new shell is ready drops the tool instead of misplacing it.
        app.tools_command_ = "help";
        app.tools_tab_ = 0;
        app.tools_until_ = now + 1000000;
        app.tick(now += 20000);
        assert(!app.tools_command_);
        std::puts(
            "PASS: Tools panel: controller, keyboard, mouse, needs Linux, busy tab, typed line");
    }
    // The Guide: opens by itself once, and every topic does what it says, with each input.
    static void guide()
    {
        char pattern[] = "/tmp/ps5term-guide-XXXXXX";
        const char *directory = mkdtemp(pattern);
        assert(directory);
        std::uint64_t now = 10000000;
        App app;
        app.connection_.~Connection();
        new (&app.connection_) Connection(no_pty());
        app.session_directory_ = app.tools_linux_path_ = "/nonexistent";
        for (int i = 0; i < 40; ++i)
            app.tick(now += 20000);
        app.guide_directory_ = "/nonexistent"; // nowhere to remember it: never by itself
        app.welcome_guide();
        assert(!app.guide_open_);
        app.guide_directory_ = directory;
        app.welcome_guide();
        assert(app.guide_open_ && app.guide_topic_ == 0 && app.guide_item_ == 1);
        app.controller(0x2000, 0x2000); // Circle closes it, and it stays closed next time.
        assert(!app.guide_open_);
        app.welcome_guide();
        assert(!app.guide_open_);

        // Keyboard: F1; topics go round; a command is typed on the input line, not run.
        app.key(Key::function, 1);
        assert(app.guide_open_ && app.guide_item_ == 0);
        app.key(Key::up);
        assert(app.guide_topic_ == ui::guide_topics - 1);
        for (int i = 0; i < 3; ++i)
            app.key(Key::down);
        assert(app.guide_topic_ == 2);
        app.key(Key::enter);
        app.key(Key::down);
        app.key(Key::enter);
        assert(!app.guide_open_ && app.editor_.text() == "cd /data/homebrew");
        app.editor_.clear();
        // What is typed in the Guide never reaches the shell.
        app.key(Key::function, 1);
        app.key(Key::character, 'x');
        app.key(Key::escape);
        assert(!app.guide_open_ && app.editor_.text().empty());

        // Controller: the actions menu; the first choice lists the files.
        app.controller(0x0002, 0x0002);
        app.controller(0x0040, 0x0040);
        app.controller(0x0040, 0x0040);
        app.controller(0x4000, 0x4000);
        assert(app.guide_open_ && !app.menu_open_);
        app.controller(0x0020, 0x0020); // right, to the choices
        app.controller(0x4000, 0x4000);
        assert(!app.guide_open_ && app.tools_command_ == std::string_view("ls -alh /data"));
        for (int i = 0; i < 40; ++i)
            app.tick(now += 20000);
        assert(!app.tools_command_);
        app.open_guide();
        app.guide_activate(0, 1);
        assert(app.guide_open_ && app.guide_topic_ == 3 && app.guide_item_ == 1);
        app.controller(0x2000, 0x2000); // back to the topics, then out
        assert(app.guide_open_ && app.guide_item_ == 0);
        app.controller(0x2000, 0x2000);
        assert(!app.guide_open_);

        // Mouse: the button in the top bar, a topic, its button, a right-click.
        click(app, ui::guide_button.x + 20, ui::guide_button.y + 10, now);
        assert(app.guide_open_);
        const auto topic = ui::guide_topic(4);
        click(app, topic.x + 20, topic.y + 10, now);
        assert(app.guide_topic_ == 4);
        const auto action = app.guide_action_rect(4, 0);
        click(app, action.x + 20, action.y + 10, now);
        assert(!app.guide_open_ && app.settings_open_);
        app.key(Key::escape);
        app.open_guide();
        click(app, 900, 500, now, 2);
        assert(!app.guide_open_ && !app.menu_open_);
        // Options leaves the Guide for Settings. Every button of every topic can be used.
        app.open_guide();
        app.controller(0x0008, 0x0008);
        assert(!app.guide_open_ && app.settings_open_);
        app.key(Key::escape);
        for (unsigned t = 0; t < ui::guide_topics; ++t)
            for (unsigned a = 0; a < app.guide_actions(t); ++a)
            {
                const auto r = app.guide_action_rect(t, a);
                assert(r.x >= 540 && r.x + r.w <= 1856 && r.y >= 108 && r.y + r.h <= 976);
                app.open_guide();
                app.guide_topic_ = t;
                app.guide_activate(t, a);
                assert(!app.guide_open_ || app.guide_topic_ != t);
                app.close_settings();
                app.tools_command_ = nullptr;
            }
        const std::string mark = std::string(directory) + "/guide.seen";
        assert(::unlink(mark.c_str()) == 0 && ::rmdir(directory) == 0);
        std::puts("PASS: Guide: once by itself, keyboard, controller, mouse, every button");
    }
};
} // namespace term
int main()
{
    term::AppTest::tools();
    term::AppTest::guide();
}
