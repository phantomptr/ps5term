// PS5Term GPL-3.0-or-later. `run` through the whole app: typed keys reach the PS5 shell's
// line editor, then the program; once it shows a full screen, keys go to it directly.
#include "app.hpp"
#include "fake_run_loader.hpp"
#include <chrono>
#include <new>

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
    static void type(App &app, std::string_view text)
    {
        for (char ch : text)
            app.key(Key::character, ch);
        app.key(Key::enter, 0);
    }
    static bool wait_for(App &app, std::uint64_t &now, bool (*done)(App &), int limit = 3000)
    {
        for (int i = 0; i < limit; ++i)
        {
            app.tick(now += 10000);
            if (done(app))
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::fprintf(stderr, "timed out; native=%d alternate=%d; the screen shows:\n",
                     app.active_connection().native(), app.model_.alternate_screen());
        print_screen(app.model_);
        return false;
    }
    static void run(const std::string &launcher, const std::string &request,
                    const std::string &terminfo, bool key_mode, int after_exit = 0)
    {
        FakeLoader loader;
        loader.key_mode = key_mode;
        loader.after_exit = after_exit;
        loader.request_path = request;
        loader.start(true);
        App app;
        // As on the console: no PTY, so the first tab is the built-in PS5 shell.
        app.connection_.~Connection();
        new (&app.connection_) Connection(no_pty());
        platform::ProgramRunner::Config config;
        config.request_path = request.c_str();
        config.launcher_path = launcher.c_str();
        config.terminfo_source = launcher.c_str();
        config.terminfo_directory = terminfo.c_str();
        config.loader_port = loader.port;
        app.connection_.configure_programs(config);
        std::uint64_t now = 10000000;
        for (int i = 0; i < 5; ++i)
            app.tick(now += 10000);
        type(app, "cd /tmp");
        for (int i = 0; i < 5; ++i)
            app.tick(now += 10000);
        type(app, "run " + launcher + " x");
        if (after_exit)
        {
            // A slow app: every look at the program is 100 ms after the last one, so reading
            // what it printed takes far longer than a second.
            const auto ended = [](App &a) { return screen_has(a.model_, "exited with status 0"); };
            const auto slow_ticks = [&](int limit)
            {
                for (int i = 0; i < limit && !ended(app); ++i)
                {
                    app.tick(now += 100000);
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                return ended(app);
            };
            if (after_exit == 1)
            {
                assert(slow_ticks(3000));
                assert(screen_has(app.model_, "line 20000 of a long answer")); // Nothing is lost.
            }
            else
            {
                assert(!slow_ticks(200)); // Still printing: shown, not cut off...
                app.key(Key::interrupt, 0);
                assert(slow_ticks(5)); // ...until Ctrl+C gives the tab back.
            }
            loader.thread.join();
            return;
        }
        assert(wait_for(app, now, [](App &a) { return screen_has(a.model_, "name?"); }));
        assert(!app.active_connection().native()); // Cooked: the line editor collects a line.
        type(app, "Ada");
        if (key_mode)
        {
            // The program asked for single keys: they go to it at once, Enter stays CR and
            // Ctrl+C is a byte for it, not a signal.
            assert(wait_for(app, now, [](App &a) { return screen_has(a.model_, "keymode"); }));
            app.tick(now += 10000);
            assert(app.active_connection().native());
            app.key(Key::character, 'x');
            app.key(Key::enter, 0);
            app.key(Key::interrupt, 0);
            assert(wait_for(app, now, [](App &a) { return screen_has(a.model_, "got=780d03"); }));
            assert(!loader.got_interrupt);
            // ...and gave them back: a line is collected again and Enter ends it.
            assert(wait_for(app, now, [](App &a) { return screen_has(a.model_, "again?"); }));
            app.tick(now += 10000);
            assert(!app.active_connection().native());
            type(app, "yes");
            assert(wait_for(app, now, [](App &a) { return screen_has(a.model_, "line yes"); }));
        }
        assert(wait_for(app, now, [](App &a) { return a.model_.alternate_screen(); }));
        app.tick(now += 10000);
        assert(app.active_connection().native()); // Full screen: keys go straight to it.
        for (char ch : std::string_view("abc"))
            app.key(Key::character, ch);
        assert(app.editor_.text().empty());
        assert(wait_for(app, now, [](App &a) { return screen_has(a.model_, "keys=abc"); }));
        app.key(Key::interrupt, 0); // Ctrl+C: SIGINT to the program.
        assert(
            wait_for(app, now, [](App &a) { return screen_has(a.model_, "stopped by signal 2"); }));
        assert(!app.active_connection().native() && !app.model_.alternate_screen());
        loader.thread.join();
    }
};
} // namespace term

int main()
{
    char directory[] = "/tmp/ps5term-app-run-XXXXXX";
    assert(mkdtemp(directory));
    const std::string launcher = std::string(directory) + "/ps5term-run.elf",
                      request = std::string(directory) + "/run/request",
                      terminfo = std::string(directory) + "/terminfo";
    FILE *file = std::fopen(launcher.c_str(), "wb");
    std::fwrite(launcher_bytes.data(), 1, launcher_bytes.size(), file);
    std::fclose(file);
    term::AppTest::run(launcher, request, terminfo, false);
    term::AppTest::run(launcher, request, terminfo, true);
    term::AppTest::run(launcher, request, terminfo, false, 1);
    term::AppTest::run(launcher, request, terminfo, false, 2);
    std::system((std::string("rm -rf ") + directory).c_str());
    std::puts("PASS: run through the app: line editor, full-screen keys, Ctrl+C, and a program "
              "that asks for single keys; output after the exit is kept, and Ctrl+C ends it");
}
