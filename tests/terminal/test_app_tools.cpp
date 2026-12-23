// PS5Term - the Tools panel, with the built-in shell behind it. GPL-3.0-or-later
#include "app.hpp"
#include "fake_run_loader.hpp"
#include <cassert>
#include <cstdio>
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
};
} // namespace term
int main()
{
    term::AppTest::tools();
}
