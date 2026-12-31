// PS5Term - draws every screen, in several languages and themes. GPL-3.0-or-later
//
// Nothing here checks how a screen looks: it checks that each one draws something of its own and
// stays inside the frame, with the address and undefined-behaviour sanitizers watching.
#include "app.hpp"
#include "app_style.hpp"
#include <cassert>
#include <cstdio>
#include <set>
#include <string_view>
#include <vector>
namespace term
{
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
    static constexpr std::size_t words = 1920 * 1080, margin = 1920;
    static constexpr std::uint32_t guard = 0x12345678;
    static constexpr unsigned screens = 18;
    static void show(App &app, unsigned screen)
    {
        using Button = ui::SettingsButton;
        switch (screen)
        {
        case 0:
            break;
        case 1:
            app.keyboard_ = true;
            app.shift_ = true;
            app.osk_modifiers_ = TerminalModel::control;
            break;
        case 2:
            app.open_menu(1800, 1000);
            break;
        case 3:
            app.open_tools();
            break;
        case 4:
            app.open_commands();
            break;
        case 5:
            app.open_search();
            break;
        case 6:
            app.open_settings();
            break;
        case 7:
            app.open_settings();
            app.settings_action(Button::about);
            break;
        case 8:
            app.open_settings();
            app.settings_action(Button::keys);
            break;
        case 9:
            app.open_settings();
            app.settings_action(Button::environments);
            break;
        case 16: // the stars coming in
        case 17: // and a name that is lit
            app.open_settings();
            app.settings_action(Button::about);
            app.open_thanks();
            assert(app.thanks_fit_); // every supporter's name has its place on the screen
            if (screen == 17)
                app.step_thanks(1);
            break;
        default:
            app.open_guide();
            app.guide_topic_ = screen - 10;
            app.guide_item_ = app.guide_actions(app.guide_topic_) ? 1 : 0;
            break;
        }
    }
    static void run()
    {
        std::vector<std::uint32_t> frame(words + 2 * margin, guard);
        ps5::demo::Canvas canvas(frame.data() + margin);
        i18n::set_run_directory("assets/i18n");
        std::set<std::uint64_t> looks;
        unsigned drawn = 0;
        for (const std::string_view language : {"en", "de", "ja", "ar"})
        {
            for (unsigned i = i18n::english; i < i18n::count(); ++i)
                if (i18n::code(i) == language)
                    i18n::select(i);
            style::apply_theme(language == "de" ? 4 : 0);
            for (unsigned screen = 0; screen < screens; ++screen)
            {
                App app;
                app.session_directory_ = app.tools_linux_path_ = "/nonexistent";
                app.now_ = 1000000;
                app.last_input_ = language == "de"   ? App::InputKind::keyboard
                                  : language == "ja" ? App::InputKind::mouse
                                                     : App::InputKind::controller;
                app.pointer_shown_.mouse(app.now_);
                app.pointer_.x = 1919;
                app.pointer_.y = 1079;
                app.feed("text \033[7mreverse\033[0m \xe4\xb8\xad\n");
                show(app, screen);
                app.draw(canvas); // the first frame of a panel coming in
                app.now_ += 60000;
                app.draw(canvas);
                app.now_ += 400000;
                app.draw(canvas);
                std::uint64_t hash = 14695981039346656037U;
                for (std::size_t i = 0; i < words; i += 3)
                    hash = (hash ^ frame[margin + i]) * 1099511628211U;
                looks.insert(hash);
                ++drawn;
                for (std::size_t i = 0; i < margin; ++i)
                    assert(frame[i] == guard && frame[margin + words + i] == guard);
            }
        }
        assert(looks.size() == drawn); // No screen or language came out as another.
        std::printf("PASS: %u screens drawn inside the frame\n", drawn);
    }
};
} // namespace term
int main()
{
    term::AppTest::run();
}
