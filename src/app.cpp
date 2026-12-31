// PS5Term - native terminal UI. GPL-3.0-or-later.
#include "app.hpp"
#include "app_style.hpp"
#include "build_info.hpp"
#include "i18n.hpp"
#include "diagnostics.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <sys/socket.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>
namespace term
{
App app;
namespace
{
using namespace style;
constexpr const char *data_directory = "/data/ps5term";
constexpr const char *speed_file = "/data/ps5term/mouse.speed";
constexpr std::string_view lower = "1234567890-=qwertyuiop[]asdfghjkl;'\\zxcvbnm,./` ";
constexpr std::string_view upper = "!@#$%^&*()_+QWERTYUIOP{}ASDFGHJKL:\"|ZXCVBNM<>?~ ";
std::string_view slice(std::string_view s, std::size_t start, std::size_t n)
{
    if (start >= s.size())
        return {};
    return {s.data() + start, n < s.size() - start ? n : s.size() - start};
}
void on_key(Key k, char ch)
{
    app.last_input_ = App::InputKind::keyboard;
    app.key(k, ch);
}
void on_raw_keyboard(std::uint32_t mods, const std::uint16_t *keys, int count, bool connected,
                     bool intercepted)
{
    app.research_keyboard(mods, keys, count, connected, intercepted);
}
} // namespace
void App::welcome() noexcept
{
    // A new install: text that can be read from the sofa. Others keep what they are used to.
    if (::mkdir(guide_directory_, 0700) == 0)
        (void)settings_.set_text_style(4);
    text_style_ = settings_.text_style();
    load_keys();
    i18n::select(settings_.language(), i18n::system_language());
    sync_terminal_size();
    ssh_enabled_ = settings_.ssh_enabled();
    speed_ = ui::load_speed(speed_file);
    log_.open("/data/ps5term/mouse.debug", "/data/ps5term/mouse.log");
    log_.line("start speed=%u%%", ui::speeds[speed_]);
    use_theme(settings_.theme());
    load_session();
    model().feed("\033[20h"); // LNM: LF also does CR
    model().feed("\033[1;36mPS5Term\033[0m\n");
    model().feed(
        i18n::plain(N_("Type help for the commands. New here? Open the Guide at the top.")));
    model().feed("\n\n");
    welcome_guide();
}
void App::submit() noexcept
{
    if (active_connection().native())
    {
        model().key(TerminalModel::Key::enter);
        return;
    }
    if (editor().text() == "clear")
    {
        clear_screen();
        editor().commit();
        return;
    }
    if (research_.queue(editor().text()))
    {
        model().feed(editor().text());
        model().feed("\n");
        editor().commit();
        scroll_ = 0;
        return;
    }
    if (!active_connection().submit(editor().text()))
        return;
    model().feed(editor().text());
    model().feed("\n");
    editor().commit();
    if (!active_tab_)
        save_history(); // The first tab's lines are there again after a restart.
    scroll_ = 0;
}
void App::key(Key k, char ch) noexcept
{
    pointer_shown_.other_input(now_);
    if (password_entry_.active())
    {
        password_key(k, ch);
        return;
    }
    // In a running Linux program every F-key is the program's (mc, htop): F2..F6
    // are app keys only elsewhere; Ctrl+Shift+S/K and the buttons still work.
    if ((ch & from_function_key) && program_owns_function_keys())
    {
        const unsigned number = k == Key::reveal_password   ? 2
                                : k == Key::edit_password   ? 3
                                : k == Key::toggle_keyboard ? 4
                                : k == Key::settings        ? 6
                                                            : 0;
        if (number)
        {
            scroll_ = 0;
            model().function_key(number, static_cast<unsigned>(ch) & 7U);
            return;
        }
    }
    if (k == Key::settings)
    {
        guide_open_ = false;
        if (settings_open_)
            close_settings();
        else
            open_settings();
        return;
    }
    if (k == Key::captured && !(settings_open_ && keys_open_))
        return; // Nothing waits for it any more.
    if (guide_open_)
    {
        guide_key(k, ch);
        return;
    }
    if (settings_open_ && keys_open_)
    {
        keys_key(k, ch);
        return;
    }
    if (settings_open_ && environments_open_)
    {
        environments_key(k, ch);
        return;
    }
    if (settings_open_ && about_open_)
    {
        if (k == Key::left || k == Key::right || k == Key::tab)
        {
            if (thanks_open_)
                step_thanks(k == Key::left ? -1 : 1);
            else
                about_thanks_ = !about_thanks_;
            return;
        }
        if (about_thanks_ && !thanks_open_ &&
            (k == Key::enter || (k == Key::character && ch == ' ')))
        {
            open_thanks();
            return;
        }
        // Nothing else to do here: every key that means "back" goes back.
        if (k == Key::escape || k == Key::enter || k == Key::backspace ||
            (k == Key::character && ch == ' ') || k == Key::function)
            close_about();
        return;
    }
    if (k == Key::tools)
    {
        if (tools_open_)
            tools_open_ = false;
        else if (!settings_open_)
            open_tools();
        return;
    }
    if (tools_open_ && !settings_open_ && k != Key::saved_commands)
    {
        tools_key(k, ch);
        return;
    }
    if (k == Key::saved_commands)
    {
        tools_open_ = false;
        if (commands_open_)
            commands_open_ = false;
        else if (!settings_open_)
            open_commands();
        return;
    }
    if (commands_open_ && !settings_open_)
    {
        commands_key(k, ch);
        return;
    }
    if (settings_open_)
    {
        constexpr ui::SettingsButton actions[] = {
            ui::SettingsButton::toggle_ssh,     ui::SettingsButton::show_password,
            ui::SettingsButton::retry,          ui::SettingsButton::restart_ssh,
            ui::SettingsButton::speed_down,     ui::SettingsButton::speed_up,
            ui::SettingsButton::toggle_linux,   ui::SettingsButton::toggle_host_mount,
            ui::SettingsButton::expand_storage, ui::SettingsButton::text_size,
            ui::SettingsButton::environments,   ui::SettingsButton::back,
            ui::SettingsButton::about,          ui::SettingsButton::language,
            ui::SettingsButton::theme,          ui::SettingsButton::keys};
        if (k == Key::tab || k == Key::down || k == Key::backtab || k == Key::up)
        {
            move_settings_focus((k == Key::backtab || k == Key::up) ? -1 : 1);
            focus_visible_ = true;
        }
        else if (k == Key::escape)
            close_settings();
        else if (k == Key::left || k == Key::right)
            set_speed(k == Key::left ? (speed_ ? speed_ - 1 : 0) : speed_ + 1);
        else if (k == Key::reveal_password)
            settings_action(ui::SettingsButton::show_password);
        else if (k == Key::edit_password)
            begin_password();
        else if (k == Key::enter || (k == Key::character && ch == ' '))
            settings_action(actions[settings_focus_]);
        else if (k == Key::reconnect)
            settings_action(ui::SettingsButton::restart_ssh);
        else if (k == Key::function && (static_cast<unsigned>(ch) & 15U) == 1)
            settings_action(ui::SettingsButton::about); // F1
        return;
    }
    if (k == Key::function && (static_cast<unsigned>(ch) & 15U) == 1 && !menu_open_ &&
        !program_owns_function_keys())
    {
        open_guide(); // F1
        return;
    }
    if (k == Key::toggle_split)
    {
        toggle_split();
        return;
    }
    if (k == Key::focus_pane)
    {
        focus_other_pane();
        return;
    }
    if (k == Key::divider_left || k == Key::divider_right)
    {
        if (split_)
        {
            move_divider(split_left_ + (k == Key::divider_left ? -80 : 80));
            return;
        }
        // Unsplit: Ctrl+Shift+Left/Right belongs to the program (modifiers shift|control).
        k = k == Key::divider_left ? Key::left : Key::right;
        ch = 5;
    }
    if (k == Key::new_tab)
    {
        new_tab();
        return;
    }
    if (k == Key::close_tab)
    {
        close_tab();
        return;
    }
    if ((k == Key::next_tab || k == Key::previous_tab) && open_tabs() < 2)
    {
        // One tab: Ctrl+PgUp/PgDn belong to the program (modifier control).
        k = k == Key::next_tab ? Key::pagedown : Key::pageup;
        ch = 4;
    }
    if (k == Key::next_tab)
    {
        cycle_tab(1);
        return;
    }
    if (k == Key::previous_tab)
    {
        cycle_tab(-1);
        return;
    }
    if (k == Key::go_tab)
    {
        const auto index = static_cast<unsigned>(static_cast<unsigned char>(ch));
        if (index < 4 && (!index || tabs_[index - 1]))
            switch_tab(index);
        else
            tab_notice_ = N_("No such tab; New tab is Ctrl+Shift+T");
        return;
    }
    if (k == Key::select_text)
    {
        if (!search_open_ && !menu_open_)
            menu_action(ui::MenuItem::select_text);
        return;
    }
    if (k == Key::search)
    {
        open_search();
        return;
    }
    if (search_open_)
    {
        search_key(k, ch);
        return;
    }
    if (output_selection_)
    {
        if (k == Key::character && ch == ' ') // Space restarts the selection here.
            selection_.begin(selection_cursor_, selection_cursor_);
        else
            selection_key(k);
        return;
    }
    if (k == Key::menu)
    {
        if (menu_open_)
            menu_open_ = false;
        else
        {
            open_menu(96, 230);
            menu_keyboard_ = true;
        }
        return;
    }
    if (menu_open_)
    {
        if (k == Key::escape)
            menu_open_ = false;
        else if (k == Key::up || k == Key::backtab || k == Key::down || k == Key::tab)
        {
            menu_keyboard_ = true;
            move_menu_focus((k == Key::up || k == Key::backtab) ? -1 : 1);
        }
        else if (k == Key::enter || (k == Key::character && ch == ' '))
        {
            menu_open_ = false;
            menu_action(static_cast<ui::MenuItem>(menu_focus_));
        }
        return; // A menu owns input; nothing reaches the shell underneath.
    }
    if (k == Key::toggle_keyboard)
    {
        keyboard_ = !keyboard_;
        sync_terminal_size();
        return;
    }
    // Native PTY mode: let the VT model encode application modes and replies.
    if (active_connection().native())
    {
        // Anything sent to the program brings the live screen back into view.
        if (k != Key::pageup && k != Key::pagedown && k != Key::copy && k != Key::menu)
            scroll_ = 0;
        const auto modifiers = static_cast<unsigned>(static_cast<unsigned char>(ch)) & 7U;
        switch (k)
        {
        case Key::tab:
        case Key::backtab:
            if (modifiers & TerminalModel::alt)
                model().raw("\x1b");
            model().key(TerminalModel::Key::tab,
                        k == Key::backtab ? TerminalModel::shift : TerminalModel::none);
            break;
        case Key::character:
            model().text(static_cast<unsigned char>(ch));
            break;
        case Key::enter:
            if (modifiers & TerminalModel::alt)
                model().raw("\x1b");
            model().key(TerminalModel::Key::enter);
            break;
        case Key::backspace:
            // Alt+Backspace deletes a word in readline; Ctrl+Backspace sends ^H.
            if (modifiers & TerminalModel::control)
                model().raw("\x08");
            else
            {
                if (modifiers & TerminalModel::alt)
                    model().raw("\x1b");
                model().key(TerminalModel::Key::backspace);
            }
            break;
        case Key::del:
            model().key(TerminalModel::Key::erase, modifiers);
            break;
        case Key::insert:
            model().key(TerminalModel::Key::insert, modifiers);
            break;
        case Key::left:
            model().key(TerminalModel::Key::left, modifiers);
            break;
        case Key::right:
            model().key(TerminalModel::Key::right, modifiers);
            break;
        case Key::up:
            model().key(TerminalModel::Key::up, modifiers);
            break;
        case Key::down:
            model().key(TerminalModel::Key::down, modifiers);
            break;
        case Key::home:
            model().key(TerminalModel::Key::home, modifiers);
            break;
        case Key::end:
            model().key(TerminalModel::Key::end, modifiers);
            break;
        // Programs such as less use the page keys on the normal screen too, so they
        // get them. Shift+PgUp/PgDn views this terminal's own scrollback.
        case Key::pageup:
            if (modifiers & TerminalModel::shift)
                scroll_ += 12;
            else
            {
                scroll_ = 0;
                model().key(TerminalModel::Key::page_up, modifiers);
            }
            break;
        case Key::pagedown:
            if (modifiers & TerminalModel::shift)
                scroll_ = scroll_ > 12 ? scroll_ - 12 : 0;
            else
            {
                scroll_ = 0;
                model().key(TerminalModel::Key::page_down, modifiers);
            }
            break;
        case Key::control:
            send_control(ch);
            break;
        case Key::alt:
            model().text(static_cast<unsigned char>(ch), TerminalModel::alt);
            break;
        case Key::function: // number | modifiers << 4
            model().function_key(static_cast<unsigned char>(ch) & 0x0fU,
                                 (static_cast<unsigned char>(ch) >> 4) & 7U);
            break;
        case Key::interrupt:
            model().raw("\x03"); // Queued, so it follows keys already typed.
            break;
        case Key::escape:
            selection_.clear();
            model().key(TerminalModel::Key::escape);
            break;
        case Key::clear:
            clear_screen();
            break;
        case Key::copy:
            copy();
            break;
        case Key::paste:
            paste();
            break;
        case Key::reconnect:
            // F5 belongs to the program while it runs. Restarting a live guest would
            // lose unsaved work; only a stopped session restarts from here.
            if (active_connection().failed())
            {
                reset_terminal();
                active_connection().reconnect();
                model().feed("[PS5Term] Reconnecting...\r\n");
            }
            else
                model().function_key(5, static_cast<unsigned>(ch) & 7U);
            break;
        default:
            break;
        }
        return;
    }
    if (history_search_ && history_search_key(k, ch))
        return;
    if (k == Key::control)
    {
        switch (ch)
        {
        case 'r':
            begin_history_search();
            break;
        case 'c':
            this->key(Key::interrupt);
            break;
        case 'l':
            clear_screen();
            break;
        case 'u':
            editor().clear();
            break;
        case 'a':
            editor().home();
            break;
        case 'e':
            editor().end();
            break;
        case 'k':
            while (editor().cursor() < editor().text().size())
                editor().erase();
            break;
        case '[':
            this->key(Key::escape);
            break;
        default:
            break; // Other control codes mean nothing to a line editor.
        }
        return;
    }
    switch (k)
    {
    case Key::tab:
        complete_line();
        break;
    case Key::backtab:
    case Key::menu:
    case Key::toggle_keyboard:
    case Key::settings:
    case Key::reveal_password:
    case Key::edit_password:
    case Key::control:
    case Key::alt:
    case Key::function:
        break;
    case Key::copy:
        copy();
        break;
    case Key::paste:
        paste();
        break;
    case Key::character:
        editor().insert({&ch, 1});
        break;
    case Key::enter:
        submit();
        break;
    case Key::backspace:
        editor().backspace();
        break;
    case Key::del:
        editor().erase();
        break;
    case Key::left:
        editor().left();
        break;
    case Key::right:
        editor().right();
        break;
    case Key::home:
        editor().home();
        break;
    case Key::end:
        editor().end();
        break;
    case Key::up:
        editor().history(-1);
        break;
    case Key::down:
        editor().history(1);
        break;
    case Key::pageup:
        scroll_ += 12;
        break;
    case Key::pagedown:
        scroll_ = scroll_ > 12 ? scroll_ - 12 : 0;
        break;
    case Key::escape:
        if (selection_.active())
        {
            selection_.clear(); // first Esc drops a mouse selection
            break;
        }
        editor().clear();
        keyboard_ = false;
        break;
    case Key::toggle_split:
    case Key::focus_pane:
    case Key::divider_left:
    case Key::divider_right:
    case Key::new_tab:
    case Key::close_tab:
    case Key::next_tab:
    case Key::previous_tab:
    case Key::select_text:
    case Key::go_tab:
    case Key::saved_commands:
    case Key::tools:
    case Key::captured:
    case Key::insert: // no insert mode in the built-in line editor
        break;
    case Key::search:
        open_search();
        break;
    case Key::interrupt:
        if (active_connection().interrupt())
        {
            editor().clear();
            model().feed("^C\n");
        }
        break;
    case Key::clear:
        clear_screen();
        break;
    case Key::reconnect:
        active_connection().reconnect();
        model().feed("\n[PS5Term] Reconnecting...\n");
        break;
    }
}
void App::tick(std::uint64_t now) noexcept
{
    now_ = now;
    if (connection_.guest_agent().alive())
    {
        bridge_active_ = true;
        bridge_.tick(now);
    }
    else if (bridge_active_)
    {
        bridge_active_ = false;
        bridge_.stop();
    }
    tick_session();
    tick_tools();
    if (keys_waiting_ && now >= keys_until_)
        stop_waiting(); // Nothing was pressed: as it was.
    const auto primary_before = model_.history_end();
    connection_.tick(model_, now);
    if (active_tab_ && primary_scroll_ && model_.history_end() > primary_before)
        primary_scroll_ += static_cast<std::size_t>(model_.history_end() - primary_before);
    for (unsigned i = 0; i < tabs_.size(); ++i)
    {
        auto &tab = tabs_[i];
        if (!tab)
            continue;
        const auto before = tab->model.history_end();
        tab->connection.tick(tab->model, now);
        if (active_tab_ != i + 1 && tab->scroll && tab->model.history_end() > before)
            tab->scroll += static_cast<std::size_t>(tab->model.history_end() - before);
    }
    if (search_open_)
    {
        search_.step(model());
        if (!search_selected_ && search_.count())
        {
            search_index_ = 0;
            search_selected_ = true;
            if (!keyboard_)
                reveal_search();
        }
    }
    if (connection_.failed() && connection_.environment() == Connection::Environment::linux_guest)
        leave_linux();
    if (pending_environment_)
    {
        if (connection_.failed() ||
            connection_.environment() != Connection::Environment::linux_guest)
            pending_environment_ = false;
        else if (connection_.guest_agent().alive())
        {
            // Let the first shell's login finish before a second session starts.
            if (!environment_ready_at_)
                environment_ready_at_ = now + 1000000;
            if (now >= environment_ready_at_)
            {
                pending_environment_ = false;
                open_environment_tab(pending_environment_name_);
            }
        }
    }
    // Once Linux runs, the guest has grown the filesystem: "start Linux to finish" is done.
    if (storage_requested_ && !connection_.storage_busy() && !connection_.storage_error() &&
        connection_.environment() == Connection::Environment::linux_guest)
        storage_requested_ = false;
    tick_environments();
    // Keep a scrolled-back view on the same lines while new output arrives.
    if (const auto end = model().history_end(); end != seen_history_end_)
    {
        if (scroll_ && end > seen_history_end_)
            scroll_ += static_cast<std::size_t>(end - seen_history_end_);
        seen_history_end_ = end;
    }
    // A selection of the other screen's text would copy the wrong characters.
    if (const auto alternate = model().alternate_screen(); alternate != was_alternate_)
    {
        was_alternate_ = alternate;
        close_search();
        output_selection_ = false;
        selection_.clear();
        drag_mode_ = 0;
        scroll_ = 0;
    }
    if (ssh_enabled_ || ssh_.uploading())
        ssh_.tick(now);
    if (now >= next_address_)
    {
        update_address();
        next_address_ = now + 5000000;
    }
    tick_diagnostics(now, active_connection().connected(), ssh_enabled_);
    research_.tick(model(), now);
    input_.raw_keyboard = on_raw_keyboard;
    input_.repeat_button = keys_.button(KeyBindings::Role::erase);
    input_.tick(now, on_key);
    keyboard_mods_ = input_.modifiers();
    MouseSample samples[16];
    int count = mouse_.poll(now, samples, 16);
    if (mouse_.status() != mouse_status_)
    {
        mouse_status_ = mouse_.status();
        log_.line("mouse status=0x%08x handle=%d", static_cast<unsigned>(mouse_status_),
                  mouse_.handle());
    }
    for (int i = 0; i < count; ++i)
        mouse(samples[i], now);
    if (mouse_.connected() != mouse_connected_)
    {
        mouse_connected_ = mouse_.connected();
        log_.line("mouse %s", mouse_connected_ ? "connected" : "disconnected");
    }
    // Dragging a selection past the top or bottom of the output scrolls it.
    if (drag_mode_ && !settings_open_ && now >= drag_scroll_at_)
    {
        const auto area = grid().area();
        const bool up = pointer_.y < area.y && scroll_ < max_scroll(),
                   down = pointer_.y >= area.y + area.h && scroll_;
        if (up || down)
        {
            scroll_ = up ? scroll_ + 1 : scroll_ - 1;
            drag_scroll_at_ = now + 60000;
            drag();
        }
    }
    controller(input_.pressed(), input_.held());
    sync_terminal_size();
}
void App::cycle_language() noexcept
{
    const unsigned next = (i18n::selected() + 1) % i18n::count();
    not_saved_ = !settings_.set_language(next);
    i18n::select(next, i18n::system_language());
}
void App::theme_model(TerminalModel &m) noexcept
{
    const auto &colors = terminal_colors();
    m.set_default_colors({colors.foreground[0], colors.foreground[1], colors.foreground[2]},
                         {0, 0, 0});
    m.set_palette(colors.ansi);
}
void App::use_theme(unsigned theme) noexcept
{
    apply_theme(theme);
    theme_model(model_);
    for (auto &tab : tabs_)
        if (tab)
            theme_model(tab->model);
}
void App::cycle_theme() noexcept
{
    const unsigned next = (current_theme() + 1) % theme_count;
    not_saved_ = !settings_.set_theme(next);
    use_theme(next);
}
void App::cycle_text_size() noexcept
{
    // Small, normal, medium (style 4: it came later), large.
    text_style_ = text_style_ == 1 ? 2 : text_style_ == 2 ? 4 : text_style_ == 4 ? 3 : 1;
    not_saved_ = !settings_.set_text_style(text_style_);
    output_selection_ = false;
    sync_terminal_size();
}
void App::sync_terminal_size() noexcept
{
    // The OSK only covers rows; geometry changes resize all affected PTYs once.
    for (unsigned i = 0; i < 4; ++i)
    {
        if (i && !tabs_[i - 1])
            continue;
        auto &m = model_at(i);
        const bool pane = split_ && (i == panes_[0] || i == panes_[1]);
        const int rows = (pane ? 564 : 580) / text_metrics::height(text_style_);
        const int cols = std::min(
            TerminalModel::max_columns,
            static_cast<int>(pane_width(i) / static_cast<int>(text_metrics::advance(text_style_))));
        if (m.rows() == rows && m.columns() == cols)
            continue;
        if (!m.resize(rows, cols))
            continue;
        connection_at(i).resize(static_cast<unsigned>(cols), static_cast<unsigned>(rows));
        saved_scroll(i) = 0;
        if (i == active_tab_)
        {
            close_search();
            selection_.clear();
            scroll_ = 0;
            seen_history_end_ = m.history_end();
        }
    }
}
void App::controller(std::uint32_t p, std::uint32_t held) noexcept
{
    if (p)
    {
        pointer_shown_.other_input(now_);
        last_input_ = InputKind::controller;
    }
    if (password_entry_.active())
    {
        password_controller(p);
        return;
    }
    if (p & 0x0008)
    {
        guide_open_ = false;
        if (settings_open_)
            close_settings();
        else
            open_settings();
        return;
    }
    if (guide_open_)
    {
        guide_controller(p);
        return;
    }
    if (settings_open_ && keys_open_)
    {
        keys_controller(p);
        return;
    }
    if (settings_open_ && environments_open_)
    {
        environments_controller(p);
        return;
    }
    if (settings_open_ && about_open_)
    {
        if (p & 0x00a0) // D-pad left or right
        {
            if (thanks_open_)
                step_thanks(p & 0x0080 ? -1 : 1);
            else
                about_thanks_ = !about_thanks_;
        }
        else if (p & 0x4000 && about_thanks_ && !thanks_open_)
            open_thanks();
        else if (p & 0x6000) // Circle or Cross
            close_about();
        return;
    }
    if (settings_open_)
    {
        if (p & 0x2000)
            close_settings();
        if (p & 0x0080)
            set_speed(speed_ ? speed_ - 1 : 0); // D-pad left/right: mouse speed
        if (p & 0x0020)
            set_speed(speed_ + 1);
        if (p & 0x1000)
            password_visible_ = !password_visible_;
        if (p & 0x0010)
            key(Key::up);
        if (p & 0x0040)
            key(Key::down);
        if (p & 0x4000)
            key(Key::enter);
#if defined(PS5TERM_OWNED_SSH)
        if (p & 0x8000)
            begin_password();
#else
        if ((p & 0x8000) && ssh_enabled_)
            ssh_.retry();
#endif
        return;
    }
    if (tools_open_)
    {
        tools_controller(p);
        return;
    }
    if (commands_open_)
    {
        commands_controller(p);
        return;
    }
    if (menu_open_)
    {
        // An open menu owns input; nothing reaches the program underneath.
        if (p & 0x2000)
            menu_open_ = false;
        if (p & 0x0010)
        {
            menu_keyboard_ = true;
            move_menu_focus(-1);
        }
        if (p & 0x0040)
        {
            menu_keyboard_ = true;
            move_menu_focus(1);
        }
        if (p & 0x4000)
        {
            menu_open_ = false;
            menu_action(static_cast<ui::MenuItem>(menu_focus_));
        }
        return;
    }
    // In the terminal every button is what the user made it (Settings > Keys and buttons);
    // selecting and searching keep the usual ones, as lists do.
    if (output_selection_ || search_open_)
        p = (p & ~0x0002U) | (keys_.translate(p) & 0x0002U);
    else
        p = keys_.translate(p);
    if (p & 0x0002) // L3: same actions menu as the keyboard and mouse.
    {
        output_selection_ = false;
        key(Key::menu);
        return;
    }
    if (output_selection_)
    {
        if (p & 0x0010)
            selection_key(Key::up);
        if (p & 0x0040)
            selection_key(Key::down);
        if (p & 0x0080)
            selection_key(Key::left);
        if (p & 0x0020)
            selection_key(Key::right);
        if (p & 0x0400)
            selection_key(Key::pageup);
        if (p & 0x0800)
            selection_key(Key::pagedown);
        if (p & 0x8000)
            selection_.begin(selection_cursor_, selection_cursor_);
        if (p & 0x4000)
            selection_key(Key::enter);
        if (p & 0x2000)
            selection_key(Key::escape);
        return;
    }
    if (search_open_)
    {
        if (p & 0x1000)
            keyboard_ = !keyboard_;
        if (p & 0x2000)
        {
            close_search();
            return;
        }
        if (p & 0x0400)
            search_move(-1);
        if (p & 0x0800)
            search_move(1);
        if (p & 0x0200)
            search_move(1);
        if (keyboard_)
        {
            move_selection(p);
            if (p & 0x0004)
                shift_ = !shift_;
            if (p & 0x4000)
                type_key(selected_);
            if (p & 0x8000)
                search_key(Key::backspace, 0);
        }
        else if (p & 0x4000)
            search_move(1);
        return;
    }
    // Native PTY mode: route controller buttons as raw terminal input.
    if (active_connection().native())
    {
        if (p & 0x1000)
            keyboard_ = !keyboard_; // Triangle: toggle on-screen keyboard
        if (p & 0x2000)
        {
            if (keyboard_)
                keyboard_ = false;
            else if (held & 0x0100)
                model().raw("\x03"); // L2+Circle: Ctrl-C
            else
                model().key(TerminalModel::Key::escape); // Circle: back, as in vi or less
        }
        if (p & 0x8000)
            model().key(TerminalModel::Key::backspace); // Square: backspace
        if (p & 0x0400)
            model().key(TerminalModel::Key::up); // L1: up (history prev)
        if (p & 0x0800)
            model().key(TerminalModel::Key::down); // R1: down (history next)
        if (p & 0x0004)
            shift_ = !shift_; // R3
        if (p & 0x0200)
            model().key(TerminalModel::Key::enter); // R2: enter
        if (keyboard_)
        {
            move_selection(p);
            if (p & 0x4000)
                type_key(selected_);
        }
        else
        {
            // A full-screen program owns the arrows; it has no scrollback to view.
            if (p & 0x0010)
            {
                if (model().alternate_screen())
                    model().key(TerminalModel::Key::up);
                else
                    scroll_ += 3; // D-pad up: scroll
            }
            if (p & 0x0040)
            {
                if (model().alternate_screen())
                    model().key(TerminalModel::Key::down);
                else
                    scroll_ = scroll_ > 3 ? scroll_ - 3 : 0;
            }
            if (p & 0x0080)
                model().key(TerminalModel::Key::left); // D-pad left: cursor left
            if (p & 0x0020)
                model().key(TerminalModel::Key::right); // D-pad right: cursor right
            if (p & 0x4000)
            {
                if (active_connection().failed())
                    key(Key::reconnect);
                else
                    keyboard_ = true; // Cross: open on-screen keyboard
            }
        }
        sync_terminal_size();
        return;
    }
    if (p & 0x1000)
        keyboard_ = !keyboard_; // Triangle
    if (p & 0x2000)
    {
        if (keyboard_)
            keyboard_ = false;
        else if (held & 0x0100)
            key(Key::interrupt);
        else if (history_search_)
            end_history_search(false);
        else
            editor().clear();
    } // Circle: back/cancel, with L2 as the deliberate interrupt modifier.
    if (p & 0x8000)
        key(Key::backspace); // Square
    if (p & 0x0400)
        key(Key::up); // L1: earlier line
    if (p & 0x0800)
        key(Key::down); // R1: later line
    if (p & 0x0004)
        shift_ = !shift_; // R3
    if (p & 0x0200)
        submit(); // R2
    if (keyboard_)
    {
        move_selection(p);
        if (p & 0x4000)
            type_key(selected_);
    }
    else
    {
        if (p & 0x0010)
            scroll_ += 3;
        if (p & 0x0040)
            scroll_ = scroll_ > 3 ? scroll_ - 3 : 0;
        if (p & 0x4000)
        {
            if (active_connection().failed())
                key(Key::reconnect);
            else if (!editor().text().empty())
                submit();
            else
                keyboard_ = true;
        }
    }
}
unsigned App::overlay_opened() const noexcept
{
    constexpr std::uint64_t opening = 120000;
    const auto passed = now_ - overlay_since_;
    return passed >= opening ? 255U : static_cast<unsigned>(passed * 255 / opening);
}
void App::draw(ps5::demo::Canvas &c) noexcept
{
    const unsigned overlay = menu_open_ ? 1U : commands_open_ ? 2U : tools_open_ ? 3U : 0U;
    if (overlay != overlay_)
    {
        overlay_ = overlay;
        overlay_since_ = now_;
    }
    if (password_entry_.active())
        draw_password(c);
    else if (guide_open_)
        draw_guide(c);
    else if (settings_open_ && about_open_ && thanks_open_)
        draw_thanks(c);
    else if (settings_open_ && about_open_)
        draw_about(c);
    else if (settings_open_ && keys_open_)
        draw_keys(c);
    else if (settings_open_ && environments_open_)
        draw_environments(c);
    else if (settings_open_)
        draw_settings(c);
    else
    {
        draw_terminal(c);
        if (search_open_)
            draw_search(c);
        if (menu_open_)
            draw_menu(c);
        if (commands_open_)
            draw_commands(c);
        if (tools_open_)
            draw_tools(c);
    }
    draw_pointer(c);
}
void App::draw_terminal(ps5::demo::Canvas &c) noexcept
{
    backdrop(c);
    title_bar(c, "PS5Term");
    const auto &connection = active_connection();
    label_button(c, ui::guide_button, tr("Guide"), 4, text, Icon::guide);
    label_button(c, ui::settings_button, tr("Settings"), 4, text, Icon::settings);
    int right = ui::guide_button.x - 20;
    right -= chip(c, right, 36,
                  connection.connected() ? tr("Ready")
                  : connection.failed()  ? tr("Not connected")
                                         : tr("Starting"),
                  connection.connected() ? cyan
                  : connection.failed()  ? red
                                         : amber,
                  true) +
             12;
    if (ssh_enabled_)
        right -= chip(c, right, 36,
                      ssh_.listening() ? tr("SSH on")
                      : ssh_.failed()  ? tr("SSH problem")
                                       : tr("SSH starting"),
                      ssh_.listening() ? cyan
                      : ssh_.failed()  ? red
                                       : amber,
                      true) +
                 12;
    if (*tab_notice_)
    {
        const auto notice = hint(tab_notice_);
        c.text(300, 46, notice, fitting(notice, right - 320, 2), muted);
    }
    draw_tabs(c);
    const int height = keyboard_ ? 398 : 626;
    card(c, 64, 202, 1792, height);
    if (split_)
    {
        const bool dragging = divider_drag_ >= 0;
        const int divider = dragging ? divider_drag_ : ui::divider_x(split_left_);
        const bool hot =
            dragging || (pointer_shown_.alpha(now_) && std::abs(pointer_.x - divider) <= 12 &&
                         pointer_.y >= 202 && pointer_.y < 202 + height);
        c.rectangle(to_unsigned(divider - (hot ? 2 : 0)), 203, hot ? 6 : 2, to_unsigned(height - 2),
                    hot ? cyan : edge);
        for (auto index : panes_)
        {
            const auto g = grid_for(index);
            const bool front = index == active_tab_;
            char title[64];
            i18n::format(title, sizeof title, trc("Tab %u%s"), index + 1,
                         front ? tr(" / INPUT") : tr(" / click to focus"));
            if (front)
                c.rounded(to_unsigned(g.left - 8), 204, to_unsigned(pane_width(index) + 16), 3, 1,
                          cyan);
            c.text(to_unsigned(g.left), 212, title, 2, front ? cyan : muted);
            draw_output(c, index);
        }
    }
    else
        draw_output(c, active_tab_);
    if (scroll_)
        (void)chip(c, 1836, 202 + height - 48, tr("Earlier output"), cyan, true);
    if (keyboard_)
        draw_keyboard(c);
    if (!connection.native())
        draw_input_line(c);
    draw_hints(c);
}
// The on-screen keyboard: 48 characters, then two rows of terminal keys.
void App::draw_keyboard(ps5::demo::Canvas &c) noexcept
{
    ButtonLook look;
    look.style = 2;
    look.centered = true;
    const auto small = [&](const ui::Rect &r, std::string_view label, bool on)
    {
        look.on = on;
        look.lit = hover(r);
        draw_button(c, r.x, r.y, r.w, r.h, label, text, look);
    };
    small(ui::osk_shift, tr("Shift"), shift_);
    small(ui::osk_delete, tr("Delete"), false);
    small(ui::osk_run, search_open_ ? tr("Next") : tr("Run"), false);
    const auto keys = shift_ ? upper : lower;
    static constexpr std::string_view terminal_keys[] = {
        "Esc", "Tab", "Ctrl", "Alt", "Left", "Down", "Up", "Right", "PgUp", "PgDn", "Home", "End",
        "F1",  "F2",  "F3",   "F4",  "F5",   "F6",   "F7", "F8",    "F9",   "F10",  "Del",  "Ins"};
    for (unsigned i = 0; i < ui::keyboard_keys; ++i)
    {
        const auto r = ui::key_rect(i);
        const unsigned x = to_unsigned(r.x), y = to_unsigned(r.y), w = to_unsigned(r.w),
                       h = to_unsigned(r.h);
        // A latched modifier stays lit until the next key uses it.
        const bool latched = (i == 50 && (osk_modifiers_ & TerminalModel::control)) ||
                             (i == 51 && (osk_modifiers_ & TerminalModel::alt));
        const bool chosen = i == selected_;
        if (chosen)
            c.glow(x, y, w, h, 8, 12, cyan, 90);
        c.rounded(x, y, w, h, 8,
                  chosen     ? cyan
                  : latched  ? selection_bg
                  : hover(r) ? hover_bg
                             : raised);
        const bool character = i < keys.size();
        const auto label = !character       ? terminal_keys[i - ui::character_keys]
                           : keys[i] == ' ' ? std::string_view("Space")
                                            : slice(keys, i, 1);
        const unsigned style = character && keys[i] != ' ' ? 4 : 2;
        c.text(x + (w - static_cast<unsigned>(label.size()) * text_metrics::advance(style)) / 2,
               y + (h - text_metrics::height(style)) / 2, label, style,
               chosen      ? bg
               : latched   ? cyan
               : character ? text
                           : muted);
    }
}
// The built-in shell's input line, below its output.
void App::draw_input_line(ps5::demo::Canvas &c) noexcept
{
    const auto &r = ui::input_area;
    c.rounded(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h), 14, surface);
    c.outline(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h), 14, 2,
              blend(edge, cyan, 90));
    c.line(88, 882, 95, 888, 3, cyan);
    c.line(95, 888, 88, 894, 3, cyan);
    if (history_search_)
    {
        // The query above the line; the match (or the draft) in it.
        char label[160];
        i18n::format(label, sizeof label,
                     history_match_ || !history_query_size_ ? trc("Search earlier lines: %s")
                                                            : trc("No earlier line has: %s"),
                     history_query_.data());
        c.text(128, 855, label, 2, history_match_ || !history_query_size_ ? cyan : amber);
    }
    constexpr auto input_window = text_metrics::input_columns - text_metrics::input_margin;
    const std::size_t offset =
        editor().cursor() > input_window ? editor().cursor() - input_window : 0;
    c.text(128, 876, slice(editor().text(), offset, text_metrics::input_columns),
           text_metrics::input_style, text);
    if (editor().text().empty() && !history_search_)
        c.text(140, 876, tr("Type a command here, for example: help"), text_metrics::input_style,
               muted);
    if ((now_ / 500000) % 2 == 0)
        c.rounded(127 +
                      static_cast<unsigned>(editor().cursor() - offset) * text_metrics::input_cell,
                  874, 3, 28, 1, cyan);
}
// Below everything: what is going on, and the keys that matter now.
void App::draw_hints(ps5::demo::Canvas &c) noexcept
{
    using Role = KeyBindings::Role;
    using Action = KeyBindings::Action;
    const auto button = [this](Role role) { return KeyBindings::button_name(keys_.button(role)); };
    char names[4][KeyBindings::name_size];
    const auto chord = [&](Action action, unsigned slot)
    { return KeyBindings::name(keys_.chord(action), names[slot]); };
    const bool armed = now_ < reconnect_armed_until_;
    const auto status =
        output_selection_ ? tr("Selecting text")
        : armed ? tr("Click Restart shell again to restart Linux. Unsaved files outside /mnt/data "
                     "are lost.")
                : tr(active_connection().status());
    const Color color = armed                             ? amber
                        : active_connection().failed()    ? red
                        : active_connection().connected() ? cyan
                                                          : muted;
    c.circle(92, 954, 4, color);
    c.text(108, 944, status, fitting(status, 1740, 2), armed ? amber : muted);
    constexpr int first = 976, second = 1016;
    const bool program = program_owns_function_keys();
    if (last_input_ == InputKind::controller)
    {
        if (output_selection_)
            key_hints(c, 84, first,
                      {{"D-pad", tr("Move")},
                       {"Square", tr("Start here")},
                       {"Cross", tr("Copy")},
                       {"Circle", tr("Cancel")}});
        else if (keyboard_)
        {
            key_hints(c, 84, first,
                      {{"D-pad", tr("Choose a key")},
                       {"Cross", tr("Type it")},
                       {button(Role::run), tr("Run")},
                       {button(Role::erase), tr("Delete")},
                       {button(Role::shift), tr("Shift")}});
            key_hints(c, 84, second,
                      {{button(Role::keyboard), tr("Close the keyboard")},
                       {button(Role::earlier), tr("Earlier line")},
                       {"L2+Circle", tr("Stop")}});
        }
        else
        {
            key_hints(c, 84, first,
                      {{button(Role::keyboard), tr("Keyboard")},
                       {button(Role::run), tr("Run")},
                       {button(Role::menu), tr("Actions menu")},
                       {"Options", tr("Settings")}});
            key_hints(c, 84, second,
                      {{"D-pad", tr("Scroll")},
                       {button(Role::earlier), tr("Earlier line")},
                       {"L2+Circle", tr("Stop")}});
        }
    }
    else if (last_input_ == InputKind::keyboard)
    {
        if (output_selection_)
            key_hints(c, 84, first,
                      {{"Space", tr("Start here")}, {"Enter", tr("Copy")}, {"Esc", tr("Cancel")}});
        else
        {
            key_hints(c, 84, first,
                      {{"Enter", tr("Run")},
                       {"Ctrl+C", tr("Stop")},
                       {chord(Action::menu, 0), tr("Actions menu")},
                       {program ? chord(Action::settings, 1) : "F6", tr("Settings")},
                       {program ? "" : "F1", program ? std::string_view{} : tr("Guide")}});
            key_hints(c, 84, second,
                      {{chord(Action::copy, 2), tr("Copy")},
                       {chord(Action::paste, 3), tr("Paste")},
                       {chord(Action::search, 0), tr("Find text")},
                       {program ? "Shift+PgUp" : "PgUp", tr("Scroll")}});
        }
    }
    else
    {
        key_hints(c, 84, first,
                  {{"", tr("Drag to select, right-click for the menu, middle-click to paste")}});
        if (active_connection().native())
            key_hints(c, 84, second,
                      {{"Shift", tr("Hold it to select in programs that use the "
                                    "mouse")}});
    }
}
void App::draw_output(ps5::demo::Canvas &c, unsigned index) noexcept
{
    auto &m = model_at(index);
    auto &connection = connection_at(index);
    const bool focused = index == active_tab_;
    auto &scroll = focused ? scroll_ : saved_scroll(index);
    const auto g = grid_for(index);
    const std::size_t visible = g.rows;
    const auto history = m.history_size();
    const auto rows = static_cast<std::size_t>(m.rows());
    const auto last = std::min(
        rows,
        visible < rows ? std::max(visible, static_cast<std::size_t>(m.cursor().row) + 1) : rows);
    const auto end = history + last;
    const auto maximum = m.alternate_screen() ? 0 : (end > visible ? end - visible : 0);
    scroll = std::min(scroll, maximum);
    const std::size_t view_end = end > scroll ? end - scroll : 0;
    const std::size_t view_start = view_end > visible ? view_end - visible : 0;
    const auto history_first = m.history_first();
    const auto history_end_id = m.history_end();
    const auto cols = g.columns;
    for (std::size_t vi = 0; vi < visible && view_start + vi < view_end; ++vi)
    {
        const std::size_t li = view_start + vi;
        const std::uint64_t serial =
            li < history ? history_first + li : history_end_id + (li - history);
        for (std::size_t col = 0; col < cols; ++col)
        {
            TerminalModel::Cell cell;
            if (li < history)
                cell = m.history_cell(history_first + li, col);
            else
                cell = m.cell(static_cast<int>(li - history), static_cast<int>(col));
            const bool found = focused && search_open_ && search_selected_ &&
                               search_index_ < search_.count() &&
                               search_.match(search_index_).line == serial &&
                               col >= search_.match(search_index_).first &&
                               col <= search_.match(search_index_).last;
            const auto cp = cell.codepoints[0];
            if (cp == 0 && cell.width == 0)
                continue;
            const unsigned x = g.left +
                               static_cast<unsigned>(col) * text_metrics::advance(text_style_),
                           y = g.top +
                               static_cast<unsigned>(vi) * text_metrics::height(text_style_);
            auto fg_rgb = cell.foreground;
            auto bg_rgb = cell.background;
            if (cell.reverse)
                std::swap(fg_rgb, bg_rgb);
            if (found)
            {
                bg_rgb = {90, 65, 15};
                fg_rgb = {255, 240, 170};
                cell.default_background = false;
            }
            if (cell.reverse || !cell.default_background)
                c.rectangle(
                    x, y, text_metrics::advance(text_style_) * (cell.width ? cell.width : 1),
                    text_metrics::height(text_style_), rgb(bg_rgb.red, bg_rgb.green, bg_rgb.blue));
            if (focused && selection_.contains(serial, col))
                c.rectangle(x, y, text_metrics::advance(text_style_),
                            text_metrics::height(text_style_), selection_bg);
            auto fg = rgb(fg_rgb.red, fg_rgb.green, fg_rgb.blue);
            if (cell.bold)
                fg = rgb(std::min(255u, static_cast<unsigned>(fg_rgb.red) + 40),
                         std::min(255u, static_cast<unsigned>(fg_rgb.green) + 40),
                         std::min(255u, static_cast<unsigned>(fg_rgb.blue) + 40));
            if (cp >= 0x20 && cp <= 0x10ffff && cp != 0x7f && cell.width > 0 && !cell.conceal &&
                !(cell.width == 2 && c.wide_glyph(x, y, cp, fg, text_style_)))
                c.glyph(x, y, cp, fg, text_style_);
            const auto span = text_metrics::advance(text_style_) * (cell.width ? cell.width : 1);
            if (cell.underline && !cell.conceal)
                c.rectangle(x, y + text_metrics::height(text_style_) - 3, span,
                            cell.underline == 2 ? 2 : 1, fg);
            if (cell.strike && !cell.conceal)
                c.rectangle(x, y + text_metrics::height(text_style_) / 2, span, 1, fg);
        }
    }
    // The built-in shell draws its own caret in the input box.
    if (focused && connection.native())
    {
        auto cur = m.cursor();
        if (cur.visible && cur.column < static_cast<int>(g.columns) && (now_ / 500000) % 2 == 0)
        {
            const std::size_t row = history + static_cast<std::size_t>(cur.row);
            if (row >= view_start && row < view_end)
            {
                const unsigned cx =
                    g.left + static_cast<unsigned>(cur.column) * text_metrics::advance(text_style_);
                const unsigned cy = g.top + static_cast<unsigned>(row - view_start) *
                                                text_metrics::height(text_style_);
                c.rectangle(cx, cy, 2, text_metrics::height(text_style_), cyan);
            }
        }
    }
}
void App::toggle_ssh() noexcept
{
    bool enabled = !ssh_enabled_;
    if (!settings_.set_ssh_enabled(enabled))
    {
        settings_error_ = true;
        model().feed("\n[Settings] Cannot save SSH preference in /data/ps5term.\n");
        return;
    }
    settings_error_ = false;
    ssh_enabled_ = enabled;
    if (enabled)
        ssh_.retry();
    else
        ssh_.cancel();
    // Settings shows the state; never write into a running program's screen.
    if (!active_connection().native())
        model().feed(enabled ? "\n[Settings] SSH enabled.\n"
                             : "\n[Settings] SSH disabled; server sessions will disconnect.\n");
}
void App::draw_qr(ps5::demo::Canvas &c, const qr::Code &code, int x, int y, int module) noexcept
{
    const int side = (code.size + 2 * qr::quiet) * module;
    c.rectangle(to_unsigned(x), to_unsigned(y), to_unsigned(side), to_unsigned(side),
                rgb(255, 255, 255));
    for (int row = 0; row < code.size; ++row)
        for (int col = 0; col < code.size; ++col)
            if (code.dark(col, row))
                c.rectangle(to_unsigned(x + (col + qr::quiet) * module),
                            to_unsigned(y + (row + qr::quiet) * module), to_unsigned(module),
                            to_unsigned(module), rgb(0, 0, 0));
}
void App::update_address() noexcept
{
    address_[0] = 0;
    // getifaddrs is not exported by the bundled libc.prx. A connected UDP socket
    // reports the default-route interface address without sending any packet.
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return;
    sockaddr_in probe{};
    probe.sin_family = AF_INET;
    probe.sin_port = htons(9);
    probe.sin_addr.s_addr = htonl(0x08080808);
    sockaddr_in local{};
    socklen_t size = sizeof(local);
    if (::connect(fd, reinterpret_cast<sockaddr *>(&probe), sizeof(probe)) == 0 &&
        ::getsockname(fd, reinterpret_cast<sockaddr *>(&local), &size) == 0)
    {
        auto value = ntohl(local.sin_addr.s_addr);
        if (value != 0 && (value >> 24) != 127)
            std::snprintf(address_.data(), address_.size(), "%u.%u.%u.%u", value >> 24,
                          (value >> 16) & 255, (value >> 8) & 255, value & 255);
    }
    ::close(fd);
}
void App::draw_settings(ps5::demo::Canvas &c) noexcept
{
    backdrop(c);
    title_bar(c, tr("Settings"));
    const auto say = [&](int x, int y, std::string_view words, int width, Color color)
    { c.text(to_unsigned(x), to_unsigned(y), words, fitting(words, width), color); };
    card(c, 64, 96, 1792, 420);
    c.text(96, 124, tr("Connect from a computer (SSH)"), 3, text);
    if (ssh_enabled_)
        label_button(c, ui::ssh_retry, tr("Restart SSH"), 4, text, Icon::restart);
    {
        const auto &r = ui::ssh_switch;
        ButtonLook look;
        look.ring = focused(r);
        look.lit = look.ring || hover(r);
        draw_button(c, r.x, r.y, r.w, r.h, ssh_enabled_ ? tr("On") : tr("Off"), text, look);
        draw_switch(c, r.x + r.w - 92, r.y + 10, ssh_enabled_);
    }
    say(96, 172, tr("Use PS5Term from another screen, and copy files both ways."), 1090, muted);
#if defined(PS5TERM_OWNED_SSH)
    constexpr const char *ssh_user = "ps5term";
#else
    constexpr const char *ssh_user = "root";
#endif
    say(96, 210,
        settings_error_ ? tr("Cannot save SSH setting. Check access to /data/ps5term.")
        : ssh_enabled_  ? tr(ssh_.status())
                        : tr("SSH is off. Turn it on to see the address and the password."),
        1090, settings_error_ ? red : (ssh_enabled_ && ssh_.listening() ? cyan : muted));
    if (ssh_enabled_ && ssh_.listening())
    {
        std::array<char, 128> command{};
        auto host = address_[0] ? address_.data() : "<PS5-IP>";
        // What it is for, then what to type; the plain commands need no translation.
        const auto row = [&](int y, std::string_view label, Color color)
        {
            say(96, y, label, 250, muted);
            c.text(360, to_unsigned(y), command.data(), fitting(command.data(), 1130), color);
        };
#if defined(PS5TERM_OWNED_SSH)
        if (Connection::linux_available())
        {
            std::snprintf(command.data(), command.size(), "ssh -p %u linux@%s", ssh_.port(), host);
            row(262, tr("Linux"), cyan);
        }
        std::snprintf(command.data(), command.size(), "command ssh -T -p %u %s@%s", ssh_.port(),
                      ssh_user, host);
        row(300, tr("PS5 commands"), cyan);
#if defined(PS5TERM_OWNED_SFTP)
        std::snprintf(command.data(), command.size(), "sftp -P %u %s@%s", ssh_.port(), ssh_user,
                      host);
        row(338, tr("Files"), cyan);
#endif
#else
        std::snprintf(command.data(), command.size(), "ssh -p %u %s@%s", ssh_.port(), ssh_user,
                      host);
        row(262, tr("PS5 commands"), cyan);
        std::snprintf(command.data(), command.size(), "sftp -P %u %s@%s", ssh_.port(), ssh_user,
                      host);
        row(300, tr("Files"), cyan);
#endif
    }
    if (ssh_enabled_ && ssh_.listening() && address_[0])
    {
        // A phone's SSH app opens ssh:// links: the Linux shell when there is one.
        char link[96];
        std::snprintf(link, sizeof link, "ssh://%s@%s:%u",
#if defined(PS5TERM_OWNED_SSH)
                      Connection::linux_available() ? "linux" : ssh_user,
#else
                      ssh_user,
#endif
                      address_.data(), ssh_.port());
        if (std::strcmp(link, ssh_qr_text_.data()) != 0)
        {
            std::snprintf(ssh_qr_text_.data(), ssh_qr_text_.size(), "%s", link);
            qr::encode(link, ssh_qr_);
        }
        if (ssh_qr_.size)
        {
            constexpr int module = 7;
            const int side = (ssh_qr_.size + 2 * qr::quiet) * module;
            draw_qr(c, ssh_qr_, 1824 - side, 190, module);
            const auto caption = tr("Scan with a phone to connect");
            const int width = static_cast<int>(i18n::cells(caption)) * 10;
            c.text(to_unsigned(1824 - std::max(side, width)), 190 + to_unsigned(side) + 12, caption,
                   2, muted);
        }
    }
    if (password_visible_)
    {
        // Once per reveal, not once per frame: this is a file open and read.
        if (!password_loaded_)
        {
            password_available_ =
                Settings::read_ssh_password(password_cache_.data(), password_cache_.size());
            password_loaded_ = true;
        }
        say(96, 380,
            password_available_ ? tr("Password:")
                                : tr("There is no password yet: turn SSH on to get one."),
            password_available_ ? 250 : 1090, muted);
        if (password_available_)
            c.text(360, 380, slice(password_cache_.data(), 0, 90), 4, cyan);
    }
    else
    {
        if (password_loaded_)
        {
            volatile char *wipe = password_cache_.data();
            for (std::size_t i = 0; i < password_cache_.size(); ++i)
                wipe[i] = 0;
            password_loaded_ = false;
        }
        say(96, 380, tr("Password:"), 250, muted);
        c.text(360, 382, "********", 4, muted);
    }
#if defined(PS5TERM_OWNED_SSH)
    c.text(96, 480, tr("Public keys: /data/ps5term/ssh/authorized_keys"), 2, muted);
#else
    c.text(96, 480, tr("Public keys: /data/ps5sshd/authorized_keys"), 2, muted);
#endif
    const bool linux = connection_.environment() == Connection::Environment::linux_guest;
    card(c, 64, 532, 1792, 204);
    c.text(96, 550, tr("Built-in Linux"), 3, text);
    label_button(c, ui::linux_switch,
                 !Connection::linux_available() ? tr("Not in this version")
                 : linux                        ? tr("Stop Linux")
                                                : tr("Start Linux"),
                 4, Connection::linux_available() ? text : muted, linux ? Icon::stop : Icon::linux);
    const bool shares = platform::LinuxSubsystem::shared_folder_available();
    if (shares && Connection::linux_available())
        label_button(c, ui::host_mount_switch,
                     host_mount_whole_ ? tr("Linux sees: everything") : tr("Linux sees: /data"), 4,
                     host_mount_whole_ ? red : text, Icon::folder);
    if (host_mount_error_)
        say(96, 654, tr("Cannot save the /mnt/ps5 choice. Check access to /data/ps5term."), 1728,
            red);
    else if (shares && host_mount_whole_)
        say(96, 654,
            linux ? tr("/ takes effect at the next Linux start. Linux root can then change or "
                       "delete whatever this app can reach.")
                  : tr("/ lets Linux root change or delete whatever this app can reach, except "
                       "PS5Term's SSH keys and Linux disks."),
            1728, red);
    else
        say(96, 654,
            shares ? tr("Files you keep go in /mnt/data. The PS5's files are in /mnt/ps5.")
                   : tr("Files you keep go in /mnt/data."),
            1728, muted);
    char storage_label[160];
    storage_status(storage_label, sizeof storage_label);
    char link_failure[160] = "";
    if (const char *why = connection_.guest_agent().failure())
        i18n::format(
            link_failure, sizeof(link_failure),
            trc("SSH link to Linux failed (%s). Stop Linux and start it again for linux@."), why);
    label_button(c, ui::environments_button, tr("Alpine, Ubuntu and disk space"), 4, text,
                 Icon::settings);
    if (storage_label[0])
        say(700, 556, storage_label, 1124, cyan);
    const bool armed = now_ < armed_until_;
    say(96, 694,
        armed && armed_button_ == ui::SettingsButton::toggle_linux
            ? tr("Press Stop Linux again to stop: Linux shells and linux@ SSH sessions end.")
        : storage_result_[0]       ? storage_result_
        : linux && link_failure[0] ? link_failure
        : linux                    ? tr(connection_.status())
                                   : tr("Linux is stopped."),
        1728, armed ? amber : muted);
    // Looks and input: two rows on the same columns. The D-pad and the arrow keys change the
    // mouse speed from anywhere on this screen.
    card(c, 64, 752, 1792, 184);
    label_button(c, ui::text_size_button,
                 text_style_ == 1   ? tr("Text: small")
                 : text_style_ == 2 ? tr("Text: normal")
                 : text_style_ == 4 ? tr("Text: medium")
                                    : tr("Text: large"),
                 4, text);
    label_button(c, ui::keys_button, tr("Keys and buttons"), 4, text, Icon::pad);
    {
        // Auto follows the console's language; the name is always in its own language.
        char language[96], choice[64];
        const auto current = i18n::name(i18n::current());
        if (i18n::selected() == i18n::automatic)
            std::snprintf(choice, sizeof choice, "%s (%.*s)", trc("Auto"),
                          static_cast<int>(current.size()), current.data());
        else
            std::snprintf(choice, sizeof choice, "%.*s", static_cast<int>(current.size()),
                          current.data());
        i18n::format(language, sizeof language, trc("Language: %s"), choice);
        label_button(c, ui::language_button, language, 4, text);
        char theme[64];
        const auto name = tr(theme_name(current_theme()));
        char name_text[48];
        std::snprintf(name_text, sizeof name_text, "%.*s", static_cast<int>(name.size()),
                      name.data());
        i18n::format(theme, sizeof theme, trc("Theme: %s"), name_text);
        label_button(c, ui::theme_button, theme, 4, text);
        for (unsigned i = 0; i < 5; ++i) // The theme's own colours.
            c.circle(to_unsigned(ui::theme_button.x + ui::theme_button.w - 124) + i * 24,
                     to_unsigned(ui::theme_button.y + 24), 8, palette[i + 1 + (i > 3)]);
    }
    c.text(96, 764, tr("Looks and controls"), 2, muted);
    if (not_saved_) // The choice holds until the app is closed, as on a full drive.
        c.text(680, 764, tr("Cannot save in /data/ps5term"), 2, red);
    say(110, 876, tr("Mouse speed"), 220, text);
    char speed[16];
    std::snprintf(speed, sizeof(speed), "%u.%02ux", ui::speeds[speed_] / 100,
                  ui::speeds[speed_] % 100);
    for (const auto &r : {ui::speed_down_rect, ui::speed_up_rect})
    {
        ButtonLook look;
        look.centered = true;
        look.ring = focused(r);
        look.lit = look.ring || hover(r);
        draw_button(c, r.x, r.y, r.w, r.h, r.x == ui::speed_up_rect.x ? "+" : "-", text, look);
    }
    c.text(441, 876, speed, 4, cyan);
    label_button(c, ui::help_password,
                 password_visible_ ? tr("Hide password") : tr("Show password"), 4, text);
#if defined(PS5TERM_OWNED_SSH)
    label_button(c, ui::help_retry, tr("Change password"), 4, text);
    if (*password_result_)
        c.text(680, 480, password_result_, 2, cyan);
#else
    label_button(c, ui::help_retry, tr("Restart SSH"), 4, muted);
#endif
    label_button(c, ui::help_back, tr("Back to terminal"), 4, text);
    label_button(c, ui::help_about, tr("About PS5Term"), 4, text);
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 1018,
                  {{"D-pad", tr("Choose")},
                   {"Cross", tr("Change")},
                   {"Circle", tr("Back")},
                   {"Triangle", tr("Show password")},
                   {"Square", tr("Change password")}});
    else if (last_input_ == InputKind::keyboard)
        key_hints(c, 84, 1018,
                  {{"Up", ""},
                   {"Down", tr("Choose")},
                   {"Enter", tr("Change")},
                   {"Esc", tr("Back")},
                   {"F2", tr("Show password")},
                   {"F3", tr("Change password")}});
    else
        key_hints(c, 84, 1018, {{"", tr("Click a button; right-click goes back")}});
}

// About: who made PS5Term, what it is built on, and the disclaimer. The console has no
// browser, so links are written out to type on a computer or phone.
void App::draw_about(ps5::demo::Canvas &c) noexcept
{
    backdrop(c);
    title_bar(c, tr("About PS5Term"));
    c.text(
        84, 104,
        tr("A terminal for a jailbroken PS5: a native shell, a real Linux shell, and SSH and SFTP "
           "from your computer."),
        2, muted);
    char line[160];
    i18n::format(line, sizeof(line), trc("Version %s    License GPL-3.0-or-later"), version);
    c.text(84, 144, line, 2, cyan);
    i18n::format(line, sizeof(line), trc("Build %.64s"), build_id);
    c.text(84, 178, line, 2, muted);

    card(c, 64, 216, 1792, 196);
    c.text(96, 244, tr("Created by"), 4, cyan);
    c.text(96, 282, "PhantomPtr", 3, cyan);
    c.text(276, 288, tr("phantomptr.com      Also by PhantomPtr: PS5Upload"), 2, muted);
    c.text(
        96, 334,
        tr("X  @phantomptr      Discord  discord.gg/fzK3xddtrM      Email  phantomptr@gmail.com"),
        2, text);
    c.text(96, 370,
           tr("Website  ps5term.phantomptr.com      Source  github.com/phantomptr/ps5term      "
              "Support  ko-fi.com/B0B81S0WUA"),
           2, text);

    card(c, 64, 432, 1792, 300);
    c.text(96, 460, tr("Built on"), 4, cyan);
    constexpr std::string_view credits[] = {
        N_("App foundation, icon and music: ps5-native-app-boilerplate by BlackBearReloaded"),
        N_("PS5 Payload SDK and shsrv by John Törnblom (ps5-payload-dev)    ps5sshd by "
           "intestinate"),
        N_("SSH and SFTP: wolfSSH and wolfSSL    Terminal: libvterm by Paul Evans"),
        N_("Linux: TinyEMU by Fabrice Bellard, libslirp (QEMU project), Buildroot, Linux, OpenSBI, "
           "musl, "
           "BusyBox; optional Alpine Linux and Ubuntu"),
        N_("Fonts: JetBrains Mono (JetBrains), font8x8 (Daniel Hepper)    Research notes: kstuff "
           "contributors, kodi-ps5"),
        N_("Each project keeps its own license. Full credits and notices: NOTICE.md in the "
           "source."),
    };
    unsigned y = 498;
    for (const auto credit : credits)
    {
        c.text(96, y, tr(credit), 2, muted);
        y += 32;
    }
    c.text(96, 696,
           tr("PS5Term is one tool among many. If something here helps you, please support the "
              "people behind the PS5 scene's tools too."),
           2, muted);

    card(c, 64, 752, 1792, 186);
    c.text(96, 780, tr("Disclaimer"), 4, cyan);
    constexpr std::string_view disclaimer[] = {
        N_("For research, education, interoperability and homebrew development. Not affiliated "
           "with or endorsed by Sony Interactive Entertainment."),
        N_("\"PlayStation\" and \"PS5\" are trademarks of Sony Interactive Entertainment Inc., "
           "used here for identification only."),
        N_("Provided as is, without warranty. A modified console can be damaged, lose data or be "
           "banned."),
        N_("Use it at your own risk, only with hardware and content you own. Full terms: "
           "DISCLAIMER.md in the source."),
    };
    y = 816;
    for (const auto line_text : disclaimer)
    {
        c.text(96, y, tr(line_text), 2, muted);
        y += 32;
    }

    label_button(c, ui::help_back, tr("Back to Settings"), 4, text);
    label_button(c, ui::about_thanks_button, tr("Thank you"), 4, text, Icon::heart);
    c.text(1500, 1026, tr("Made with love for the PS5 scene."), 2, muted);
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 1018,
                  {{"D-pad", tr("Choose")}, {"Cross", tr("Open")}, {"Circle", tr("Back")}});
    else if (last_input_ == InputKind::keyboard)
        key_hints(c, 84, 1018, {{"Esc", tr("Back")}});
}

// ---- Mouse -----------------------------------------------------------------

ui::Grid App::grid_for(unsigned index) const noexcept
{
    ui::Grid g;
    const auto &m = model_at(index);
    const bool pane = split_ && (index == panes_[0] || index == panes_[1]);
    g.left = pane && index == panes_[1] ? 96 + split_left_ + 68 : 96;
    g.top = pane ? 238 : 222;
    g.cell_width = static_cast<int>(text_metrics::advance(text_style_));
    g.row_height = static_cast<int>(text_metrics::height(text_style_));
    g.rows = keyboard_ ? std::min(static_cast<std::size_t>(m.rows()),
                                  static_cast<std::size_t>((pane ? 360 : 380) / g.row_height))
                       : static_cast<std::size_t>(m.rows());
    g.columns = std::min(static_cast<std::size_t>(m.columns()),
                         static_cast<std::size_t>(pane_width(index) / g.cell_width));
    g.rows = std::min(g.rows, static_cast<std::size_t>((pane ? 564 : 580) / g.row_height));
    return g;
}
ui::Grid App::grid() const noexcept
{
    return grid_for(active_tab_);
}
// The last line in view at scroll 0. Normally the screen's end; while the on-screen
// keyboard covers rows, it follows the cursor so the line being typed stays visible.
std::size_t App::view_end() const noexcept
{
    const auto rows = static_cast<std::size_t>(model().rows()), visible = grid().rows;
    std::size_t last = rows;
    if (visible < rows)
        last = std::max(visible, static_cast<std::size_t>(model().cursor().row) + 1);
    const auto end = model().history_size() + std::min(last, rows);
    return end > scroll_ ? end - scroll_ : 0;
}
std::size_t App::max_scroll() const noexcept
{
    // A full-screen program's screen has no history to look at.
    if (model().alternate_screen())
        return 0;
    const auto rows = static_cast<std::size_t>(model().rows()), visible = grid().rows;
    std::size_t last = rows;
    if (visible < rows)
        last = std::max(visible, static_cast<std::size_t>(model().cursor().row) + 1);
    const auto end = model().history_size() + std::min(last, rows);
    return end > visible ? end - visible : 0;
}
bool App::hover(const ui::Rect &rect) const noexcept
{
    return pointer_shown_.alpha(now_) &&
           !((menu_open_ || tools_open_ || commands_open_) && !settings_open_) &&
           rect.contains(pointer_.x, pointer_.y);
}
// The output position under (x, y), clamped to the visible lines.
ui::TextPos App::text_at(int x, int y) noexcept
{
    auto g = grid();
    if (scroll_ > max_scroll())
        scroll_ = max_scroll();
    auto cell = ui::cell_at(g, x, y);
    const auto history = model().history_size();
    const auto history_first = model().history_first();
    const auto history_end_id = model().history_end();
    const std::size_t view_end = App::view_end();
    std::size_t view_start = view_end > g.rows ? view_end - g.rows : 0;
    std::size_t li = view_start + cell.row;
    if (li >= view_end && view_end > 0)
        li = view_end - 1;
    std::uint64_t serial = li < history ? history_first + li : history_end_id + (li - history);
    return {serial, cell.col};
}
void App::unit(ui::TextPos at, unsigned mode, ui::TextPos &first, ui::TextPos &last) const noexcept
{
    first = last = at;
    const auto cols = static_cast<std::size_t>(model().columns());
    if (mode == 3)
    {
        first.col = 0;
        last.col = cols - 1;
    }
    else if (mode == 2)
    {
        const auto history_end = model().history_end();
        char line_buf[256];
        std::size_t len = 0;
        for (std::size_t c = 0; c < cols && len < sizeof(line_buf); ++c)
        {
            TerminalModel::Cell cell;
            if (at.line < history_end)
                cell = model().history_cell(at.line, c);
            else
                cell = model().cell(static_cast<int>(at.line - history_end), static_cast<int>(c));
            auto cp = cell.codepoints[0];
            line_buf[len++] = (cp >= 0x20 && cp <= 0x7e) ? static_cast<char>(cp) : ' ';
        }
        auto span = ui::word_at({line_buf, len}, at.col);
        first.col = span.first;
        last.col = span.last;
    }
}
void App::mouse(const MouseSample &s, std::uint64_t now) noexcept
{
    now_ = now;
    if (!s.connected)
    {
        mouse_buttons_ = focus_mouse_buttons_ = 0;
        drag_mode_ = 0;
        return;
    }
    if (!s.dx && !s.dy && !s.wheel && !s.buttons && !mouse_buttons_)
        return;
    last_input_ = InputKind::mouse;
    pointer_shown_.mouse(now);
    focus_visible_ = false;
    menu_keyboard_ = false;
    if (s.dx || s.dy)
    {
        pointer_.move(s.dx, s.dy, ui::speeds[speed_]);
        if (divider_drag_ >= 0)
            divider_drag_ = ui::divider_x(ui::split_clamp(pointer_.x - 96 - 40));
        else if (drag_mode_)
            drag();
    }
    if (divider_drag_ >= 0)
    {
        mouse_buttons_ = s.buttons;
        if (!(s.buttons & 1))
        {
            // Resize the terminals once, on release, not on every motion sample.
            move_divider(divider_drag_ - 96 - 40);
            divider_drag_ = -1;
        }
        return;
    }
    if (split_ && !guide_open_ && !settings_open_ && !password_entry_.active() && !menu_open_ &&
        !search_open_ && !commands_open_ && !tools_open_ && (s.buttons & 1) &&
        !(mouse_buttons_ & 1) && std::abs(pointer_.x - ui::divider_x(split_left_)) <= 12 &&
        pointer_.y >= 202 && pointer_.y < 202 + (keyboard_ ? 420 : 626))
    {
        divider_drag_ = ui::divider_x(split_left_);
        mouse_buttons_ = s.buttons;
        return;
    }
    if (focus_mouse_buttons_)
    {
        focus_mouse_buttons_ &= s.buttons;
        mouse_buttons_ = s.buttons;
        return; // Suppress the entire focus gesture through button release.
    }
    const auto pressed = s.buttons & ~mouse_buttons_, released = mouse_buttons_ & ~s.buttons;
    mouse_buttons_ = s.buttons;
    if (tools_open_ && !settings_open_ && !password_entry_.active())
    {
        // Like the saved commands list: click a row, right-click closes.
        if (pressed & 1)
            tools_click();
        if (pressed & 2)
            tools_open_ = false;
        if (released & 1)
            drag_mode_ = 0;
        return;
    }
    if (commands_open_ && !settings_open_ && !password_entry_.active())
    {
        // The saved commands list owns the mouse: click a row, right-click closes.
        if (pressed & 1)
            commands_click();
        if (pressed & 2)
            commands_open_ = false;
        if (released & 1)
            drag_mode_ = 0;
        return;
    }
    if (((pressed & 7U) || s.wheel) && focus_pointer_pane())
    {
        mouse_buttons_ = s.buttons;
        focus_mouse_buttons_ = s.buttons;
        if (pressed & 7U)
            return;
    }
    if (mouse_to_program(pressed, released, s.wheel))
        return;
    if (pressed & 1)
        left_press(now);
    if (pressed & 2)
    {
        drag_mode_ = 0;
        if (password_entry_.active())
            password_entry_.cancel();
        else if (guide_open_)
            guide_open_ = false;
        else if (search_open_)
            close_search();
        else if (settings_open_ && about_open_)
            close_about();
        else if (settings_open_ && keys_open_)
        {
            if (keys_waiting_)
                stop_waiting();
            else
                close_keys();
        }
        else if (settings_open_ && environments_open_)
            environments_open_ = false;
        else if (settings_open_)
            close_settings(); // right-click = back, like Circle
        else if (menu_open_)
            menu_open_ = false;
        else
        {
            open_menu(pointer_.x, pointer_.y);
            menu_keyboard_ = false;
        }
        log_.line("right x=%d y=%d menu=%d", pointer_.x, pointer_.y, menu_open_ ? 1 : 0);
    }
    if ((pressed & 4) && !settings_open_ && !guide_open_)
    {
        menu_open_ = false;
        // As on a computer: the middle button pastes what was just selected.
        if (selection_.active())
            copy();
        if (search_open_)
            search_key(Key::paste, 0);
        else
            paste();
    }
    if (released & 1)
        drag_mode_ = 0;
    if (s.wheel)
    {
        if (search_open_)
            search_move(s.wheel > 0 ? -1 : 1);
        else
            wheel(s.wheel);
    }
}
// A program that asked for mouse events gets them over its screen. Holding Shift
// keeps the terminal's own selection, as in other terminals.
bool App::mouse_to_program(std::uint32_t pressed, std::uint32_t released, int notches) noexcept
{
    // Shift, or Select text from the actions menu (mouse-only users), selects text
    // instead of clicking in a program that uses the mouse.
    if (!active_connection().native() || guide_open_ || settings_open_ || menu_open_ ||
        search_open_ || scroll_ || output_selection_ ||
        model().mouse_reporting() == TerminalModel::MouseReporting::none || (keyboard_mods_ & 0x22))
        return false;
    const auto g = grid();
    const bool inside = g.area().contains(pointer_.x, pointer_.y);
    if (!inside && !(released & 7U))
        return false;
    const auto end = view_end();
    const auto start = end > g.rows ? end - g.rows : 0;
    const auto cell = ui::cell_at(g, pointer_.x, pointer_.y);
    const auto line = start + cell.row;
    const auto history = model().history_size();
    if (line >= history)
        model().mouse_move(static_cast<int>(line - history), static_cast<int>(cell.col));
    // Device bits are left, right, middle; terminal buttons are left, middle, right.
    constexpr unsigned buttons[] = {1, 3, 2};
    for (unsigned i = 0; i < 3; ++i)
    {
        if (pressed & (1U << i))
            model().mouse_button(buttons[i], true);
        if (released & (1U << i))
            model().mouse_button(buttons[i], false);
    }
    for (int i = 0, count = std::min(std::abs(notches), 10); i < count; ++i)
        model().mouse_button(notches > 0 ? 4 : 5, true);
    return inside;
}
void App::left_press(std::uint64_t now) noexcept
{
    const int x = pointer_.x, y = pointer_.y;
    if (guide_open_)
    {
        guide_click();
        return;
    }
    if (!settings_open_ && !password_entry_.active() && !menu_open_)
    {
        if (ui::guide_button.contains(x, y))
        {
            open_guide();
            return;
        }
        if (ui::split_button.contains(x, y))
        {
            toggle_split();
            return;
        }
        if (ui::tools_button.contains(x, y))
        {
            open_tools();
            return;
        }
        unsigned free = 1;
        while (free < 4 && tabs_[free - 1])
            ++free;
        if (free < 4 && ui::new_tab_button(free).contains(x, y))
        {
            new_tab();
            return;
        }
        if (active_tab_ && ui::close_tab_button(active_tab_).contains(x, y))
        {
            close_tab();
            return;
        }
        for (unsigned i = 0; i < 4; ++i)
            if (ui::tab_button(i).contains(x, y))
            {
                switch_tab(i);
                return;
            }
    }
    if (search_open_)
    {
        if (ui::search_previous.contains(x, y))
            search_move(-1);
        else if (ui::search_next.contains(x, y))
            search_move(1);
        else if (ui::search_refresh.contains(x, y))
            refresh_search();
        else if (ui::search_close.contains(x, y))
            close_search();
        else if (keyboard_ && ui::osk_shift.contains(x, y))
            shift_ = !shift_;
        else if (keyboard_ && ui::osk_delete.contains(x, y))
            search_key(Key::backspace, 0);
        else if (keyboard_ && ui::osk_run.contains(x, y))
            search_move(1);
        else if (keyboard_ && ui::key_at(x, y) >= 0)
            type_key(static_cast<std::size_t>(ui::key_at(x, y)));
        else if (ui::keyboard_button.contains(x, y))
            keyboard_ = !keyboard_;
        else if (ui::settings_button.contains(x, y))
            open_settings();
        return;
    }
    if (settings_open_)
    {
        settings_click();
        return;
    }
    if (menu_open_)
    {
        menu_open_ = false;
        const int row = ui::menu_row(menu_, x, y);
        const auto item = row >= 0 && static_cast<std::size_t>(row) < menu_count_
                              ? menu_rows_[static_cast<std::size_t>(row)]
                              : ui::MenuItem::none;
        log_.line("menu item=%d", static_cast<int>(item));
        if (item != ui::MenuItem::none)
            menu_action(item);
        return;
    }
    if (keyboard_)
    {
        int index = ui::key_at(x, y);
        if (index >= 0)
        {
            type_key(static_cast<std::size_t>(index));
            return;
        }
    }
    switch (ui::main_button_at(x, y, keyboard_))
    {
    case ui::MainButton::settings:
        log_.line("click settings");
        open_settings();
        return;
    case ui::MainButton::keyboard:
        key(Key::toggle_keyboard);
        return;
    case ui::MainButton::reconnect:
        // A click restarts a live guest only when confirmed: it would lose unsaved work.
        if (active_connection().native() && !active_connection().failed())
        {
            if (now_ >= reconnect_armed_until_)
            {
                reconnect_armed_until_ = now_ + 5000000;
                return;
            }
            reconnect_armed_until_ = 0;
            reset_terminal();
            active_connection().reconnect();
            model().feed("[PS5Term] Reconnecting...\r\n");
            return;
        }
        key(Key::reconnect);
        return;
    case ui::MainButton::interrupt:
        key(Key::interrupt);
        return;
    case ui::MainButton::shift:
        shift_ = !shift_;
        return;
    case ui::MainButton::del:
        key(Key::backspace);
        return;
    case ui::MainButton::run:
        submit();
        return;
    case ui::MainButton::none:
        break;
    }
    if (ui::input_area.contains(x, y))
    {
        constexpr auto input_window = text_metrics::input_columns - text_metrics::input_margin;
        std::size_t offset =
            editor().cursor() > input_window ? editor().cursor() - input_window : 0;
        editor().move_to(ui::input_cursor(x, offset, editor().text().size()));
        log_.line("click input x=%d cursor=%zu", x, editor().cursor());
        return;
    }
    if (!grid().area().contains(x, y))
    {
        selection_.clear();
        return;
    }
    auto at = text_at(x, y);
    unsigned count = clicks_.press(now, x, y);
    drag_mode_ = count;
    drag_anchor_ = at;
    if (count == 1)
        selection_.clear(); // a plain click deselects; dragging selects
    else
    {
        ui::TextPos first, last;
        unit(at, count, first, last);
        selection_.begin(first, last);
    }
    log_.line("click output x=%d y=%d line=%llu col=%zu clicks=%u", x, y,
              static_cast<unsigned long long>(at.line), at.col, count);
}
void App::drag() noexcept
{
    auto at = text_at(pointer_.x, pointer_.y);
    if (drag_mode_ == 1 && !selection_.active())
    {
        if (at == drag_anchor_)
            return;
        selection_.begin(drag_anchor_, drag_anchor_);
    }
    ui::TextPos first, last;
    unit(at, drag_mode_, first, last);
    selection_.extend(first, last);
}
void App::wheel(int notches) noexcept
{
    if (settings_open_ || guide_open_)
        return;
    menu_open_ = false;
    // A full-screen program has no scrollback here: the wheel moves it instead.
    if (model().alternate_screen())
    {
        const auto arrow = notches > 0 ? TerminalModel::Key::up : TerminalModel::Key::down;
        for (int i = 0, count = std::min(std::abs(notches) * 3, 30); i < count; ++i)
            model().key(arrow);
        return;
    }
    scroll_ = ui::wheel_scroll(scroll_, notches, (keyboard_mods_ & 0x22) != 0, max_scroll());
    log_.line("wheel %d scroll=%zu", notches, scroll_);
}
void App::settings_click() noexcept
{
    if (password_entry_.active())
    {
        password_focus_ = 0;
        const int index = ui::key_at(pointer_.x, pointer_.y);
        if (index >= 0)
        {
            if (static_cast<std::size_t>(index) < ui::character_keys)
            {
                selected_ = static_cast<unsigned>(index);
                const auto keys = shift_ ? upper : lower;
                if (selected_ < keys.size())
                    password_entry_.insert(keys[selected_]);
            }
        }
        else if (ui::osk_shift.contains(pointer_.x, pointer_.y))
            shift_ = !shift_;
        else if (ui::osk_delete.contains(pointer_.x, pointer_.y))
            password_entry_.backspace();
        else if (ui::osk_run.contains(pointer_.x, pointer_.y))
            accept_password();
        else if (ui::help_back.contains(pointer_.x, pointer_.y))
            password_entry_.cancel();
        return;
    }
    if (about_open_)
    {
        if (ui::help_back.contains(pointer_.x, pointer_.y))
            close_about();
        else if (!thanks_open_ && ui::about_thanks_button.contains(pointer_.x, pointer_.y))
            open_thanks();
        return;
    }
    if (keys_open_)
    {
        keys_click();
        return;
    }
    if (environments_open_)
    {
        environments_click();
        return;
    }
    auto button = ui::settings_button_at(pointer_.x, pointer_.y);
    log_.line("settings click x=%d y=%d button=%d", pointer_.x, pointer_.y,
              static_cast<int>(button));
    focus_visible_ = false;
    settings_action(button);
}
void App::settings_action(ui::SettingsButton button) noexcept
{
    if (button == ui::SettingsButton::restart_ssh)
        settings_focus_ = 3;
    else if (button == ui::SettingsButton::toggle_ssh)
        settings_focus_ = 0;
    else if (button == ui::SettingsButton::show_password)
        settings_focus_ = 1;
    else if (button == ui::SettingsButton::retry)
        settings_focus_ = 2;
    else if (button == ui::SettingsButton::speed_down)
        settings_focus_ = 4;
    else if (button == ui::SettingsButton::speed_up)
        settings_focus_ = 5;
    else if (button == ui::SettingsButton::toggle_linux)
        settings_focus_ = 6;
    else if (button == ui::SettingsButton::toggle_host_mount)
        settings_focus_ = 7;
    else if (button == ui::SettingsButton::text_size)
        settings_focus_ = 9;
    else if (button == ui::SettingsButton::environments)
        settings_focus_ = 10;
    else if (button == ui::SettingsButton::back)
        settings_focus_ = 11;
    else if (button == ui::SettingsButton::about)
        settings_focus_ = 12;
    else if (button == ui::SettingsButton::language)
        settings_focus_ = 13;
    else if (button == ui::SettingsButton::keys)
        settings_focus_ = 15;
    switch (button)
    {
    case ui::SettingsButton::restart_ssh:
        if (ssh_enabled_)
            ssh_.retry();
        break;
    case ui::SettingsButton::toggle_ssh:
        toggle_ssh();
        break;
    case ui::SettingsButton::show_password:
        password_visible_ = !password_visible_;
        break;
    case ui::SettingsButton::retry:
#if defined(PS5TERM_OWNED_SSH)
        begin_password();
#else
        if (ssh_enabled_)
            ssh_.retry();
#endif
        break;
    case ui::SettingsButton::toggle_host_mount:
        if (platform::LinuxSubsystem::shared_folder_available() && Connection::linux_available())
        {
            host_mount_error_ = !connection_.set_linux_mounts_whole_console(!host_mount_whole_);
            if (!host_mount_error_)
                host_mount_whole_ = !host_mount_whole_;
        }
        break;
    case ui::SettingsButton::environments:
        open_environments();
        break;
    case ui::SettingsButton::text_size:
        cycle_text_size();
        break;
    case ui::SettingsButton::theme:
        cycle_theme();
        break;
    case ui::SettingsButton::keys:
        open_keys();
        break;
    case ui::SettingsButton::toggle_linux:
        // Stopping ends every Linux shell and SSH linux@ session: ask once more.
        if (connection_.environment() == Connection::Environment::linux_guest && !confirmed(button))
            break;
        switch_tab(0);
        if (connection_.select_environment(connection_.environment() ==
                                                   Connection::Environment::linux_guest
                                               ? Connection::Environment::console
                                               : Connection::Environment::linux_guest))
        {
            // Show the shell that just started (or the PS5 shell after stopping).
            reset_terminal();
            close_settings();
        }
        break;
    case ui::SettingsButton::back:
        close_settings();
        break;
    case ui::SettingsButton::about:
        open_about();
        break;
    case ui::SettingsButton::language:
        cycle_language();
        break;
    case ui::SettingsButton::speed_down:
        set_speed(speed_ ? speed_ - 1 : 0);
        break;
    case ui::SettingsButton::speed_up:
        set_speed(speed_ + 1);
        break;
    case ui::SettingsButton::expand_storage:
    case ui::SettingsButton::none:
        break;
    }
}
void App::menu_action(ui::MenuItem item) noexcept
{
    switch (item)
    {
    case ui::MenuItem::toggle_split:
        toggle_split();
        break;
    case ui::MenuItem::focus_pane:
        focus_other_pane();
        break;
    case ui::MenuItem::divider_left:
    case ui::MenuItem::divider_right:
        move_divider(split_left_ + (item == ui::MenuItem::divider_left ? -80 : 80));
        break;
    case ui::MenuItem::new_tab:
        new_tab();
        break;
    case ui::MenuItem::close_tab:
        close_tab();
        break;
    case ui::MenuItem::next_tab:
        cycle_tab(1);
        break;
    case ui::MenuItem::previous_tab:
        cycle_tab(-1);
        break;
    case ui::MenuItem::search:
        open_search();
        break;
    case ui::MenuItem::tools:
        open_tools();
        break;
    case ui::MenuItem::guide:
        open_guide();
        break;
    case ui::MenuItem::settings:
        open_settings();
        break;
    case ui::MenuItem::saved_commands:
        open_commands();
        break;
    case ui::MenuItem::select_text:
        keyboard_ = false;
        output_selection_ = true;
        selection_cursor_ = text_at(grid().left, grid().top);
        selection_.begin(selection_cursor_, selection_cursor_);
        break;
    case ui::MenuItem::copy:
        copy();
        break;
    case ui::MenuItem::paste:
        paste();
        break;
    case ui::MenuItem::select_all:
        select_all();
        break;
    case ui::MenuItem::clear:
        clear_screen();
        break;
    case ui::MenuItem::none:
        break;
    }
}
void App::selection_key(Key k) noexcept
{
    const auto first = model().history_first();
    const auto last = model().history_end() + static_cast<std::uint64_t>(model().rows() - 1);
    const auto cols = static_cast<std::size_t>(model().columns());
    selection_cursor_.line = std::clamp(selection_cursor_.line, first, last);
    if (k == Key::escape)
    {
        output_selection_ = false;
        selection_.clear();
        return;
    }
    if (k == Key::enter || k == Key::copy)
    {
        copy();
        output_selection_ = false;
        return;
    }
    if (k == Key::left && selection_cursor_.col)
        --selection_cursor_.col;
    if (k == Key::right && selection_cursor_.col + 1 < cols)
        ++selection_cursor_.col;
    if (k == Key::up && selection_cursor_.line > first)
        --selection_cursor_.line;
    if (k == Key::down && selection_cursor_.line < last)
        ++selection_cursor_.line;
    if (k == Key::pageup)
        selection_cursor_.line -= std::min<std::uint64_t>(12, selection_cursor_.line - first);
    if (k == Key::pagedown)
        selection_cursor_.line += std::min<std::uint64_t>(12, last - selection_cursor_.line);
    if (k == Key::home)
        selection_cursor_.col = 0;
    if (k == Key::end)
        selection_cursor_.col = cols - 1;
    selection_.extend(selection_cursor_, selection_cursor_);
    // Keep the selected end visible without sending arrows to the running program.
    const auto cursor_index = static_cast<std::size_t>(selection_cursor_.line - first);
    const auto end = view_end(), rows = grid().rows;
    if (cursor_index >= end)
        scroll_ -= std::min(scroll_, cursor_index - end + 1);
    else if (cursor_index + rows < end)
        scroll_ += end - rows - cursor_index;
    scroll_ = std::min(scroll_, max_scroll());
}
void App::copy() noexcept
{
    if (!selection_.active())
        return;
    clipboard_.resize(
        ui::selection_text(model(), selection_, clipboard_.buffer(), ui::Clipboard::capacity));
    log_.line("copy %zu bytes", clipboard_.text().size());
}
void App::paste() noexcept
{
    if (settings_open_ || clipboard_.text().empty())
        return;
    insert_text(clipboard_.text());
}
// Text into the program (as a paste) or into the built-in shell's input line.
void App::insert_text(std::string_view value) noexcept
{
    std::size_t size = 0;
    if (active_connection().native())
    {
        // A program gets line structure intact: newline becomes Enter and tabs stay.
        // Other control bytes go, so pasted text can never end bracketed paste early.
        for (char ch : value)
        {
            const auto byte = static_cast<unsigned char>(ch);
            if (ch == '\n')
                ch = '\r';
            else if ((byte < 32 && ch != '\t' && ch != '\r') || byte == 127)
                continue;
            if (size == paste_buffer_.size())
                break;
            paste_buffer_[size++] = ch;
        }
        scroll_ = 0;
        model().paste({paste_buffer_.data(), size});
    }
    else
    {
        char line[Editor::limit];
        size = ui::paste_text(value, line, sizeof(line));
        editor().insert({line, size});
    }
    log_.line("paste %zu bytes", size);
}
void App::select_all() noexcept
{
    const auto first_id = model().history_first();
    const auto model_rows = static_cast<std::size_t>(model().rows());
    const auto cols = static_cast<std::size_t>(model().columns());
    const auto last_id = model().history_end() + model_rows - 1;
    selection_.begin({first_id, 0}, {first_id, 0});
    selection_.extend({last_id, cols - 1}, {last_id, cols - 1});
    log_.line("select all");
}
#if defined(PS5TERM_OWNED_SSH)
int AppGuest::open(unsigned columns, unsigned rows, std::string_view term, std::string_view command,
                   bool terminal) noexcept
{
    if (!Connection::linux_available())
        return -1;
    auto &connection = app_.connection_;
    if (connection.environment() != Connection::Environment::linux_guest)
    {
        if (!connection.select_environment(Connection::Environment::linux_guest))
            return -1;
        app_.switch_tab(0);
        app_.reset_terminal();
        return 0;
    }
    if (connection.failed())
    {
        app_.switch_tab(0);
        app_.reset_terminal();
        connection.reconnect();
        return 0;
    }
    auto &agent = connection.guest_agent();
    if (agent.failed())
        return ssh::guest_link_failed; // Fail fast instead of a silent two-minute wait.
    return agent.alive() ? agent.open(columns, rows, term, command, terminal) : 0;
}
std::size_t AppGuest::write(int handle, std::string_view bytes) noexcept
{
    return app_.connection_.guest_agent().write(handle, bytes);
}
std::size_t AppGuest::read(int handle, char *bytes, std::size_t capacity) noexcept
{
    return app_.connection_.guest_agent().read(handle, bytes, capacity);
}
void AppGuest::resize(int handle, unsigned columns, unsigned rows) noexcept
{
    app_.connection_.guest_agent().resize(handle, columns, rows);
}
void AppGuest::finish_input(int handle) noexcept
{
    app_.connection_.guest_agent().finish_input(handle);
}
void AppGuest::close(int handle) noexcept
{
    app_.connection_.guest_agent().close(handle);
}
int AppGuest::poll(int handle, int *status) noexcept
{
    const auto state = app_.connection_.guest_agent().state(handle, status);
    return state == platform::GuestAgent::State::exited ? 1
           : state == platform::GuestAgent::State::gone ? -1
                                                        : 0;
}
#endif
// A new session must not inherit the last one's modes, colors, history or typing.
// Linux ended by itself (poweroff) or did not start: the first tab is the PS5's shell again,
// under what Linux wrote last. Without this it stays a dead Linux that Settings calls running.
void App::leave_linux() noexcept
{
    char reason[256];
    const auto status = connection_.status();
    std::snprintf(reason, sizeof reason, "%.*s", static_cast<int>(status.size()), status.data());
    if (!connection_.select_environment(Connection::Environment::console))
        return; // it is still ending: asked again at the next tick
    // What a full-screen program may have left: the other screen, mouse reports, colours. That
    // also moves the cursor, so it goes back below the text.
    model_.feed("\033[?1049l\033[?1000;1002;1003;1006;2004l\033[!p\033[0m\033[20h\033[999;1H\n");
    model_.feed(reason);
    model_.feed("\n\n");
}
void App::reset_terminal() noexcept
{
    editor().clear();
    keyboard_ = false;
    shift_ = false;
    osk_modifiers_ = 0;
    clear_screen();
    model().feed("\033c");
    model().clear_history();
    std::array<char, 4096> discarded{};
    while (model().take_output(discarded))
    {
    }
}
// Ctrl+key as the program expects: a C0 control byte, in order with other keys.
bool App::send_control(char character) noexcept
{
    char ch = character;
    if (ch >= 'A' && ch <= 'Z')
        ch = static_cast<char>(ch - 'A' + 'a');
    char code = 0;
    if (ch >= 'a' && ch <= 'z')
        code = static_cast<char>(ch - 'a' + 1);
    else
        switch (ch)
        {
        case '@':
        case '2':
        case ' ':
            code = 0;
            break;
        case '[':
        case '3':
            code = 27;
            break;
        case '\\':
        case '4':
            code = 28;
            break;
        case ']':
        case '5':
            code = 29;
            break;
        case '^':
        case '6':
            code = 30;
            break;
        case '_':
        case '-':
        case '/':
        case '7':
            code = 31;
            break;
        case '?':
        case '8':
            code = 127;
            break;
        default:
            return false;
        }
    scroll_ = 0;
    return model().raw({&code, 1});
}
void App::clear_screen() noexcept
{
    close_search();
    output_selection_ = false;
    model().feed("\033[2J\033[H");
    selection_.clear();
    drag_mode_ = 0;
    scroll_ = 0;
}
void App::open_about() noexcept
{
    about_open_ = true;
    about_thanks_ = false;
}
void App::close_about() noexcept
{
    if (thanks_open_)
        close_thanks();
    else
        about_open_ = false;
}
void App::open_settings() noexcept
{
    close_search();
    output_selection_ = false;
    settings_open_ = true;
    close_thanks();
    about_open_ = false;
    environments_open_ = false;
    close_keys();
    settings_focus_ = 0;
    host_mount_whole_ = active_connection().linux_mounts_whole_console();
    host_mount_error_ = false;
    focus_visible_ = true;
    password_visible_ = false;
    password_entry_.cancel();
    menu_open_ = false;
    commands_open_ = tools_open_ = false;
}
void App::close_settings() noexcept
{
    settings_open_ = false;
    close_thanks();
    about_open_ = false;
    environments_open_ = false;
    close_keys();
    password_visible_ = false;
    password_entry_.cancel();
}
void App::set_speed(std::size_t index) noexcept
{
    if (index >= ui::speeds.size())
        index = ui::speeds.size() - 1;
    if (index == speed_)
        return;
    speed_ = index;
    bool saved = ui::save_speed(data_directory, speed_file, speed_);
    not_saved_ = !saved;
    log_.line("speed %u%% saved=%d", ui::speeds[speed_], saved ? 1 : 0);
}
void App::move_selection(std::uint32_t p) noexcept
{
    const auto count = static_cast<unsigned>(ui::keyboard_keys);
    if (p & 0x0010)
        selected_ = (selected_ + count - 12) % count;
    if (p & 0x0040)
        selected_ = (selected_ + 12) % count;
    if (p & 0x0080)
        selected_ = (selected_ + count - 1) % count;
    if (p & 0x0020)
        selected_ = (selected_ + 1) % count;
}
// A terminal-key press: modifiers go straight to a program; the line editor and
// scrollback handle it through the normal key path otherwise.
// The on-screen Shift applies to terminal keys as well (Shift+Tab, Shift+arrows).
void App::terminal_key(TerminalModel::Key terminal, Key fallback) noexcept
{
    if (shift_ && fallback == Key::tab)
        fallback = Key::backtab;
    if (search_open_)
    {
        key(fallback);
        return;
    }
    const unsigned modifiers = osk_modifiers_ | (shift_ ? TerminalModel::shift : 0U);
    if (active_connection().native() && modifiers)
        model().key(terminal, modifiers);
    else
        key(fallback);
    osk_modifiers_ = 0;
}
void App::type_key(std::size_t index) noexcept
{
    selected_ = static_cast<unsigned>(index);
    log_.line("osk key=%zu", index);
    auto keys = shift_ ? upper : lower;
    if (index < keys.size())
    {
        const char character = keys[index];
        if (search_open_)
        {
            key(Key::character, character);
            return;
        }
        if (osk_modifiers_ & TerminalModel::control)
            key(Key::control, character);
        else if (osk_modifiers_ & TerminalModel::alt)
            key(Key::alt, character);
        else if (active_connection().native())
            model().text(static_cast<unsigned char>(character));
        else
            key(Key::character, character); // The line editor, or a history search.
        osk_modifiers_ = 0;
        return;
    }
    using T = TerminalModel;
    switch (index)
    {
    case 48:
        terminal_key(T::Key::escape, Key::escape);
        break;
    case 49:
        terminal_key(T::Key::tab, Key::tab);
        break;
    case 50:
        osk_modifiers_ ^= T::control;
        break;
    case 51:
        osk_modifiers_ ^= T::alt;
        break;
    case 52:
        terminal_key(T::Key::left, Key::left);
        break;
    case 53:
        terminal_key(T::Key::down, Key::down);
        break;
    case 54:
        terminal_key(T::Key::up, Key::up);
        break;
    case 55:
        terminal_key(T::Key::right, Key::right);
        break;
    case 56:
        terminal_key(T::Key::page_up, Key::pageup);
        break;
    case 57:
        terminal_key(T::Key::page_down, Key::pagedown);
        break;
    case 58:
        terminal_key(T::Key::home, Key::home);
        break;
    case 59:
        terminal_key(T::Key::end, Key::end);
        break;
    case 70:
        terminal_key(T::Key::erase, Key::del);
        break;
    case 71:
        terminal_key(T::Key::insert, Key::insert);
        break;
    default:
        if (index >= 60 && index < 70) // F1..F10, for programs such as htop and mc
        {
            if (active_connection().native() && !search_open_)
                model().function_key(static_cast<unsigned>(index - 59),
                                     osk_modifiers_ | (shift_ ? T::shift : 0U));
            else if (index == 60)
                open_guide();
            else
                tab_notice_ = N_("F-keys go to Linux programs; the built-in shell has none");
            osk_modifiers_ = 0;
        }
        break;
    }
}
void App::draw_menu(ps5::demo::Canvas &c) noexcept
{
    const auto &m = menu_;
    panel(c, m.x, m.y, m.w, m.h, overlay_opened());
    const int pointed = !menu_keyboard_ && pointer_shown_.alpha(now_)
                            ? ui::menu_row(m, pointer_.x, pointer_.y)
                            : -1;
    for (std::size_t i = 0; i < menu_count_; ++i)
    {
        const auto item = menu_rows_[i];
        const bool enabled = menu_enabled(item);
        const int y = m.y + 8 + static_cast<int>(i) * ui::menu_item_height;
        const bool lit = menu_keyboard_ ? item == static_cast<ui::MenuItem>(menu_focus_)
                                        : enabled && pointed == static_cast<int>(i);
        if (lit)
            c.rounded(to_unsigned(m.x + 8), to_unsigned(y), to_unsigned(m.w - 16),
                      ui::menu_item_height, 10, hover_bg);
        if (lit && menu_keyboard_)
            c.outline(to_unsigned(m.x + 8), to_unsigned(y), to_unsigned(m.w - 16),
                      ui::menu_item_height, 10, 2, cyan);
        // The app's own screens, then the text, then the tabs.
        if (item == ui::MenuItem::copy || item == ui::MenuItem::new_tab)
            c.rectangle(to_unsigned(m.x + 24), to_unsigned(y), to_unsigned(m.w - 48), 1, edge);
        const auto icon = item == ui::MenuItem::tools            ? Icon::tools
                          : item == ui::MenuItem::guide          ? Icon::guide
                          : item == ui::MenuItem::settings       ? Icon::settings
                          : item == ui::MenuItem::saved_commands ? Icon::prompt
                          : item == ui::MenuItem::new_tab        ? Icon::plus
                          : item == ui::MenuItem::close_tab      ? Icon::close
                          : item == ui::MenuItem::toggle_split   ? Icon::split
                                                                 : Icon::none;
        draw_icon(c, icon, to_unsigned(m.x + 24), to_unsigned(y + 10), cyan);
        const auto label = tr(ui::menu_label(item));
        c.text(to_unsigned(m.x + 64), to_unsigned(y + 10), label, fitting(label, m.w - 80),
               enabled ? text : blend(surface, muted, 140));
    }
}
bool App::focused(const ui::Rect &r) const noexcept
{
    if (!settings_open_ || !focus_visible_)
        return false;
    const auto same = [&r](const ui::Rect &other) { return r.x == other.x && r.y == other.y; };
    if (about_open_)
        return same(about_thanks_ && !thanks_open_ ? ui::about_thanks_button : ui::help_back);
    if (environments_open_)
    {
        const auto rect = ui::env_button_rect(environments_focus_);
        return same(rect);
    }
    if (password_entry_.active())
        return (password_focus_ == 1 && same(ui::osk_shift)) ||
               (password_focus_ == 2 && same(ui::osk_delete)) ||
               (password_focus_ == 3 && same(ui::osk_run)) ||
               (password_focus_ == 4 && same(ui::help_back));
    return (settings_focus_ == 0 && same(ui::ssh_switch)) ||
           (settings_focus_ == 1 && same(ui::help_password)) ||
           (settings_focus_ == 2 && same(ui::help_retry)) ||
           (settings_focus_ == 3 && same(ui::ssh_retry)) ||
           (settings_focus_ == 4 && same(ui::speed_down_rect)) ||
           (settings_focus_ == 5 && same(ui::speed_up_rect)) ||
           (settings_focus_ == 6 && same(ui::linux_switch)) ||
           (settings_focus_ == 7 && same(ui::host_mount_switch)) ||
           (settings_focus_ == 9 && same(ui::text_size_button)) ||
           (settings_focus_ == 10 && same(ui::environments_button)) ||
           (settings_focus_ == 11 && same(ui::help_back)) ||
           (settings_focus_ == 12 && same(ui::help_about)) ||
           (settings_focus_ == 13 && same(ui::language_button)) ||
           (settings_focus_ == 14 && same(ui::theme_button)) ||
           (settings_focus_ == 15 && same(ui::keys_button));
}
void App::label_button(ps5::demo::Canvas &c, const ui::Rect &r, std::string_view label,
                       unsigned scale, ps5::demo::Color color, Icon icon) noexcept
{
    ButtonLook look;
    look.icon = icon;
    look.style = scale;
    look.ring = focused(r);
    look.lit = look.ring || hover(r);
    draw_button(c, r.x, r.y, r.w, r.h, label, color, look);
}
void App::draw_pointer(ps5::demo::Canvas &c) noexcept
{
    unsigned alpha = pointer_shown_.alpha(now_);
    if (!alpha)
    {
        pointer_shown_.shown = false;
        return;
    }
    // Arrow, 2 px per cell: '#' outline, 'o' fill, hotspot at the tip.
    // Plain char rows (no pointers, so it stays in .rodata).
    static constexpr char arrow[17][12] = {
        "#",        "##",       "#o#",       "#oo#",       "#ooo#",       "#oooo#",
        "#ooooo#",  "#oooooo#", "#ooooooo#", "#oooooooo#", "#ooooo#####", "#oo#oo#",
        "#o# #oo#", "##  #oo#", "#    #oo#", "     #oo#",  "      ##"};
    const auto outline = blend(bg, rgb(0, 0, 0), alpha),
               fill = blend(bg, rgb(255, 255, 255), alpha);
    const auto x = to_unsigned(pointer_.x), y = to_unsigned(pointer_.y);
    for (unsigned row = 0; row < sizeof(arrow) / sizeof(arrow[0]); ++row)
        for (unsigned col = 0; col < 12 && arrow[row][col]; ++col)
            if (arrow[row][col] != ' ')
                c.rectangle(x + col * 2, y + row * 2, 2, 2,
                            arrow[row][col] == '#' ? outline : fill);
}
} // namespace term

namespace term
{
void App::begin_password() noexcept
{
#if defined(PS5TERM_OWNED_SSH)
    password_visible_ = false;
    password_result_ = "";
    password_entry_.begin();
    selected_ = 0;
    shift_ = false;
    password_focus_ = 0;
#endif
}
void App::accept_password() noexcept
{
    if (!password_entry_.advance())
        return;
#if defined(PS5TERM_OWNED_SSH)
    if (ssh_.set_password(password_entry_.value()))
    {
        password_entry_.cancel();
        password_result_ = trc("Password saved. SSH clients disconnected.");
        return;
    }
#endif
    password_entry_.failed();
}
void App::password_key(Key key, char ch) noexcept
{
    if (key == Key::tab || key == Key::backtab)
    {
        password_focus_ = (password_focus_ + (key == Key::backtab ? 4 : 1)) % 5;
        focus_visible_ = true;
        return;
    }
    if (password_focus_ && (key == Key::enter || (key == Key::character && ch == ' ')))
    {
        if (password_focus_ == 1)
            shift_ = !shift_;
        else if (password_focus_ == 2)
            password_entry_.backspace();
        else if (password_focus_ == 3)
            accept_password();
        else
            password_entry_.cancel();
        return;
    }
    switch (key)
    {
    case Key::character:
        password_focus_ = 0;
        password_entry_.insert(ch);
        break;
    case Key::backspace:
        password_entry_.backspace();
        break;
    case Key::del:
        password_entry_.erase();
        break;
    case Key::left:
        password_entry_.left();
        break;
    case Key::right:
        password_entry_.right();
        break;
    case Key::home:
        password_entry_.home();
        break;
    case Key::end:
        password_entry_.end();
        break;
    case Key::enter:
        accept_password();
        break;
    case Key::escape:
        password_entry_.cancel();
        break;
    case Key::settings:
        close_settings();
        break;
    default:
        break; // Never copy, paste, reveal or send a secret to the terminal.
    }
}
void App::password_controller(std::uint32_t p) noexcept
{
    if (p & 0x0008)
    {
        close_settings();
        return;
    }
    if (p & 0x2000)
    {
        password_entry_.cancel();
        return;
    }
    if (p & 0x0004)
        shift_ = !shift_;
    if (p & 0x8000)
        password_entry_.backspace();
    if (p & 0x0010)
        selected_ = (selected_ + 36) % 48;
    if (p & 0x0040)
        selected_ = (selected_ + 12) % 48;
    if (p & 0x0080)
        selected_ = (selected_ + 47) % 48;
    if (p & 0x0020)
        selected_ = (selected_ + 1) % 48;
    const auto keys = shift_ ? upper : lower;
    if ((p & 0x4000) && selected_ < keys.size())
        password_entry_.insert(keys[selected_]);
    if (p & 0x0200)
        accept_password();
}
void App::draw_password(ps5::demo::Canvas &c) noexcept
{
    backdrop(c);
    title_bar(c, tr("Change SSH password"));
    const auto say = [&](int y, std::string_view words, unsigned largest, Color color)
    { c.text(96, to_unsigned(y), words, fitting(words, 1700, largest), color); };
    card(c, 64, 108, 1792, 440);
    say(148, password_entry_.confirming() ? tr("Type it once more") : tr("New password"), 3, text);
    say(206, tr(password_entry_.message()), 4, cyan);
    const bool typing = password_focus_ == 0 && focus_visible_;
    c.rounded(96, 260, 1728, 72, 12, raised);
    c.outline(96, 260, 1728, 72, 12, 2, typing ? cyan : edge);
    for (unsigned i = 0; i < password_entry_.size(); ++i)
        c.circle(124 + i * 22, 296, 6, text);
    c.rounded(113 + static_cast<unsigned>(password_entry_.cursor()) * 22, 278, 3, 36, 1, cyan);
    say(370, tr("Saving disconnects SSH clients. The host key and public keys stay the same."), 4,
        muted);
    ButtonLook look;
    look.centered = true;
    look.style = 2;
    const auto small = [&](const ui::Rect &r, std::string_view label, bool on)
    {
        look.on = on;
        look.ring = focused(r);
        look.lit = look.ring || hover(r);
        draw_button(c, r.x, r.y, r.w, r.h, label, text, look);
    };
    small(ui::osk_shift, tr("Shift"), shift_);
    small(ui::osk_delete, tr("Delete"), false);
    small(ui::osk_run, password_entry_.confirming() ? tr("Save") : tr("Next"), false);
    const auto keys = shift_ ? upper : lower;
    for (unsigned i = 0; i < 48; ++i)
    {
        const auto r = ui::key_rect(i);
        const bool chosen = i == selected_;
        if (chosen)
            c.glow(to_unsigned(r.x), to_unsigned(r.y), 135, 30, 8, 12, cyan, 90);
        c.rounded(to_unsigned(r.x), to_unsigned(r.y), 135, 30, 8,
                  chosen     ? cyan
                  : hover(r) ? hover_bg
                             : raised);
        const bool space = i < keys.size() && keys[i] == ' ';
        if (i < keys.size())
            c.text(to_unsigned(r.x) + (space ? 42 : 61), to_unsigned(r.y) + (space ? 5 : 3),
                   space ? "Space" : slice(keys, i, 1), space ? 2 : 4, chosen ? bg : text);
    }
    label_button(c, ui::help_back, tr("Cancel"), 4, text);
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 1018,
                  {{"D-pad", tr("Choose a key")},
                   {"Cross", tr("Type it")},
                   {"R3", tr("Shift")},
                   {"Square", tr("Delete")},
                   {"R2", password_entry_.confirming() ? tr("Save") : tr("Next")}});
    else if (last_input_ == InputKind::keyboard)
        key_hints(c, 84, 1018,
                  {{"Enter", password_entry_.confirming() ? tr("Save") : tr("Next")},
                   {"Esc", tr("Cancel")}});
}
} // namespace term

namespace term
{
void App::open_search() noexcept
{
    output_selection_ = menu_open_ = false;
    selection_.clear();
    drag_mode_ = 0;
    search_open_ = true;
    keyboard_ = false;
    osk_modifiers_ = 0;
    refresh_search();
}
void App::close_search() noexcept
{
    if (search_open_)
        keyboard_ = false;
    search_open_ = search_selected_ = false;
}
void App::refresh_search() noexcept
{
    search_index_ = 0;
    search_selected_ = false;
    search_.start(model(), search_editor_.text());
}
void App::reveal_search() noexcept
{
    if (!search_selected_ || search_index_ >= search_.count())
        return;
    const auto match = search_.match(search_index_);
    const auto first = model().history_first(), end = model().history_end();
    if (match.line < first || match.line >= end + static_cast<std::uint64_t>(model().rows()))
    {
        refresh_search();
        return;
    }
    const auto total = model().history_size() + static_cast<std::size_t>(model().rows());
    const auto index = static_cast<std::size_t>(match.line - first);
    scroll_ = std::min(max_scroll(), total > index + grid().rows ? total - index - grid().rows : 0);
}
void App::search_move(int direction) noexcept
{
    if (!search_.count())
        return;
    keyboard_ = false;
    search_index_ = direction < 0 ? (search_index_ + search_.count() - 1) % search_.count()
                                  : (search_index_ + 1) % search_.count();
    search_selected_ = true;
    reveal_search();
}
void App::search_key(Key k, char ch) noexcept
{
    if (k == Key::escape || k == Key::interrupt)
    {
        close_search();
        return;
    }
    if (k == Key::toggle_keyboard)
    {
        keyboard_ = !keyboard_;
        return;
    }
    if (k == Key::enter || k == Key::down)
    {
        search_move(1);
        return;
    }
    if (k == Key::backtab || k == Key::up)
    {
        search_move(-1);
        return;
    }
    if (k == Key::reconnect)
    {
        refresh_search();
        return;
    }
    const auto before = search_editor_.text();
    // Editor mutations use the query buffer only. Never call model().key/raw here.
    if (k == Key::character && ch >= 32 && ch <= 126 && before.size() < TerminalSearch::query_limit)
        search_editor_.insert({&ch, 1});
    else if (k == Key::paste)
    {
        auto value = clipboard_.text();
        if (value.size() <= TerminalSearch::query_limit - before.size())
            search_editor_.insert(value);
    }
    else if (k == Key::backspace)
        search_editor_.backspace();
    else if (k == Key::del)
        search_editor_.erase();
    else if (k == Key::left)
    {
        search_editor_.left();
        return;
    }
    else if (k == Key::right)
    {
        search_editor_.right();
        return;
    }
    else if (k == Key::home)
    {
        search_editor_.home();
        return;
    }
    else if (k == Key::end)
    {
        search_editor_.end();
        return;
    }
    else if (k == Key::control && ch == 'a')
    {
        search_editor_.home();
        return;
    }
    else if (k == Key::control && ch == 'e')
    {
        search_editor_.end();
        return;
    }
    else if (k == Key::clear || (k == Key::control && ch == 'u'))
        search_editor_.clear();
    else
        return;
    refresh_search();
}
void App::draw_search(ps5::demo::Canvas &c) noexcept
{
    c.rounded(64, 850, 1792, 76, 14, surface);
    c.outline(64, 850, 1792, 76, 14, 2, cyan);
    c.text(88, 856, tr("Find text"), 2, cyan);
    const auto query = search_editor_.text();
    const auto cursor = search_editor_.cursor();
    // The query is validated UTF-8. Render codepoints rather than one '?' per
    // encoded byte, and keep the insertion point visible for long queries.
    std::size_t begin = cursor > 90 ? cursor - 90 : 0;
    while (begin && (static_cast<unsigned char>(query[begin]) & 0xc0) == 0x80)
        --begin;
    unsigned x = 88, caret = x;
    for (std::size_t i = begin; i < query.size() && x < 1014;)
    {
        if (i == cursor)
            caret = x;
        const auto byte = static_cast<unsigned char>(query[i++]);
        unsigned cp = byte, remaining = 0;
        if (byte >= 0xc0)
        {
            remaining = byte < 0xe0 ? 1 : byte < 0xf0 ? 2 : 3;
            cp = byte & ((1u << (6 - remaining)) - 1);
        }
        while (remaining--)
            cp = (cp << 6) | (static_cast<unsigned char>(query[i++]) & 63);
        c.glyph(x, 886, cp, text, 2);
        x += text_metrics::advance(2);
        if (i == cursor)
            caret = x;
    }
    c.rectangle(caret, 884, 2, 20, cyan);
    label_button(c, ui::search_previous, tr("Previous"), 4, text);
    label_button(c, ui::search_next, tr("Next"), 4, text);
    label_button(c, ui::search_refresh, tr("Refresh"), 4, text);
    label_button(c, ui::search_close, tr("Close"), 4, text);
    c.rectangle(64, 936, 1792, 130, bg);
    char status[96];
    std::snprintf(status, sizeof(status), "%zu / %zu%s%s", search_selected_ ? search_index_ + 1 : 0,
                  search_.count(), search_.truncated() ? "+" : "",
                  search_.busy() ? trc(" (searching)") : "");
    c.text(84, 942, status, 4, cyan);
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 984,
                  {{"R1", tr("Next")},
                   {"L1", tr("Previous")},
                   {"Triangle", tr("Keyboard")},
                   {"Circle", tr("Close")}});
    else
        key_hints(c, 84, 984,
                  {{"Enter", tr("Next")},
                   {"Up", tr("Previous")},
                   {"F5", tr("Refresh")},
                   {"Esc", tr("Close")}});
}
} // namespace term

namespace term
{
void App::toggle_split() noexcept
{
    if (split_)
    {
        split_ = false;
        sync_terminal_size();
        tab_notice_ = N_("Full-width view; both shells keep running");
        return;
    }
    const auto first = active_tab_;
    unsigned second = first;
    for (unsigned step = 1; step < 4; ++step)
    {
        const auto i = (first + step) % 4;
        if (!i || tabs_[i - 1])
        {
            second = i;
            break;
        }
    }
    if (second == first)
    {
        if (!new_tab())
            return;
        second = active_tab_;
    }
    panes_ = {first, second};
    split_ = true;
    switch_tab(second);
    sync_terminal_size();
    tab_notice_ = N_("Input goes to the highlighted pane; focus with Ctrl+Shift+O or L3 Actions");
}
void App::focus_other_pane() noexcept
{
    if (split_)
        switch_tab(panes_[active_tab_ == panes_[0] ? 1 : 0]);
    else
        tab_notice_ = N_("Split first to show two terminal panes");
}
int App::pane_width(unsigned index) const noexcept
{
    if (!split_ || (index != panes_[0] && index != panes_[1]))
        return 1720;
    return index == panes_[0] ? split_left_ : ui::split_total - split_left_;
}
void App::move_divider(int left) noexcept
{
    if (!split_)
    {
        tab_notice_ = N_("Split first to show two terminal panes");
        return;
    }
    left = ui::split_clamp(left);
    if (left == split_left_)
        return;
    split_left_ = left;
    sync_terminal_size(); // both panes' programs see their new width
    tab_notice_ = N_("Divider moved; drag it, Ctrl+Shift+Left/Right, or L3 Actions");
}
bool App::focus_pointer_pane() noexcept
{
    if (!split_ || guide_open_ || settings_open_ || password_entry_.active() || menu_open_ ||
        search_open_ || drag_mode_)
        return false;
    const auto other = panes_[active_tab_ == panes_[0] ? 1 : 0];
    if (!grid_for(other).area().contains(pointer_.x, pointer_.y))
        return false;
    switch_tab(other);
    // Consume the focus click; it must not select text or reach a running program.
    mouse_buttons_ = 0;
    return true;
}
bool App::new_tab(bool console) noexcept
{
    for (unsigned i = 0; i < tabs_.size(); ++i)
    {
        if (tabs_[i])
            continue;
        auto *peer =
            !console && active_connection().environment() == Connection::Environment::linux_guest
                ? &connection_.guest_agent()
                : nullptr;
        if (peer && !peer->alive())
        {
            tab_notice_ = N_("Linux is starting or stopped; retry New tab when ready");
            return false;
        }
        auto tab =
            std::unique_ptr<Tab>(new (std::nothrow) Tab(model().rows(), model().columns(), peer));
        if (!tab || !tab->model.healthy())
        {
            tab_notice_ = N_("Cannot allocate a terminal tab");
            return false;
        }
        theme_model(tab->model);
        tabs_[i] = std::move(tab);
        switch_tab(i + 1);
        tab_notice_ =
            N_("New tab uses the current shell type; Settings controls the shared Linux VM");
        return true;
    }
    tab_notice_ = N_("Four tabs maximum. Close a tab before opening another.");
    return false;
}
void App::switch_tab(unsigned index) noexcept
{
    if (index > tabs_.size() || (index && !tabs_[index - 1]) || index == active_tab_)
        return;
    if (active_tab_)
        tabs_[active_tab_ - 1]->scroll = scroll_;
    else
        primary_scroll_ = scroll_;
    for (unsigned i = 0; i < 3; ++i)
        if (mouse_buttons_ & (1u << i))
            model().mouse_button(i == 0 ? 1 : i == 1 ? 3 : 2, false);
    close_search();
    selection_.clear();
    output_selection_ = menu_open_ = keyboard_ = false;
    drag_mode_ = mouse_buttons_ = osk_modifiers_ = 0;
    reconnect_armed_until_ = 0;
    if (split_ && index != panes_[0] && index != panes_[1])
        panes_[active_tab_ == panes_[1] ? 1 : 0] = index;
    active_tab_ = index;
    scroll_ = index ? tabs_[index - 1]->scroll : primary_scroll_;
    seen_history_end_ = model().history_end();
    was_alternate_ = model().alternate_screen();
    sync_terminal_size();
}
// Settings focus follows the screen from top to bottom (indexes are the actions[]
// order in key()) and skips controls that are not shown.
// A second press within five seconds confirms an action that ends work.
std::string_view App::pick(std::string_view keyboard, std::string_view mouse,
                           std::string_view controller) const noexcept
{
    return last_input_ == InputKind::keyboard ? keyboard
           : last_input_ == InputKind::mouse  ? mouse
                                              : controller;
}
bool App::confirmed(ui::SettingsButton button) noexcept
{
    if (armed_button_ == button && now_ < armed_until_)
    {
        armed_button_ = ui::SettingsButton::none;
        armed_until_ = 0;
        return true;
    }
    armed_button_ = button;
    armed_until_ = now_ + 5000000;
    return false;
}
void App::move_settings_focus(int direction) noexcept
{
    static constexpr unsigned order[] = {0, 3, 1, 2, 6, 7, 10, 13, 14, 9, 4, 5, 15, 11, 12};
    constexpr unsigned count = sizeof order / sizeof *order;
    unsigned at = 0;
    while (at < count && order[at] != settings_focus_)
        ++at;
    // Only the /mnt/ps5 choice is hidden when unavailable (see draw_settings).
    const bool shares =
        Connection::linux_available() && platform::LinuxSubsystem::shared_folder_available();
    for (unsigned step = 0; step < count; ++step)
    {
        at = (at + (direction < 0 ? count - 1 : 1U)) % count;
        const unsigned candidate = order[at];
        if (candidate != 7 || shares)
        {
            settings_focus_ = candidate;
            return;
        }
    }
}
bool App::menu_enabled(ui::MenuItem item) const noexcept
{
    return item == ui::MenuItem::copy    ? selection_.active()
           : item == ui::MenuItem::paste ? !clipboard_.text().empty()
                                         : true;
}
// The actions that make sense now: no tabs to go to with one tab, no divider without a split.
void App::open_menu(int x, int y) noexcept
{
    menu_count_ = 0;
    for (const auto item : ui::menu_order)
    {
        const bool several = open_tabs() > 1;
        const bool shown =
            item == ui::MenuItem::close_tab ? active_tab_ != 0
            : item == ui::MenuItem::next_tab || item == ui::MenuItem::previous_tab ? several
            : item == ui::MenuItem::focus_pane || item == ui::MenuItem::divider_left ||
                    item == ui::MenuItem::divider_right
                ? split_
                : true;
        if (shown)
            menu_rows_[menu_count_++] = item;
    }
    menu_ = ui::menu_rect(x, y, menu_count_);
    menu_focus_ = static_cast<unsigned>(menu_rows_[0]);
    menu_open_ = true;
}
// Keyboard and controller focus skips actions that cannot run now.
void App::move_menu_focus(int direction) noexcept
{
    std::size_t at = 0;
    while (at + 1 < menu_count_ && menu_rows_[at] != static_cast<ui::MenuItem>(menu_focus_))
        ++at;
    for (std::size_t step = 0; step < menu_count_; ++step)
    {
        at = (at + (direction < 0 ? menu_count_ - 1 : 1U)) % menu_count_;
        if (menu_enabled(menu_rows_[at]))
            break;
    }
    menu_focus_ = static_cast<unsigned>(menu_rows_[at]);
}
bool App::program_owns_function_keys() const noexcept
{
    return !guide_open_ && !settings_open_ && !menu_open_ && !search_open_ && !output_selection_ &&
           !commands_open_ && !tools_open_ && active_connection().native() &&
           active_connection().connected();
}
unsigned App::open_tabs() const noexcept
{
    return 1U + static_cast<unsigned>(std::count_if(tabs_.begin(), tabs_.end(),
                                                    [](const auto &tab) { return bool(tab); }));
}
void App::cycle_tab(int direction) noexcept
{
    unsigned index = active_tab_;
    for (unsigned i = 0; i < 4; ++i)
    {
        index = (index + (direction < 0 ? 3 : 1)) % 4;
        if (!index || tabs_[index - 1])
        {
            switch_tab(index);
            return;
        }
    }
}
void App::close_tab() noexcept
{
    if (!active_tab_)
    {
        tab_notice_ = N_("Primary tab owns the subsystem; use Settings to stop Linux");
        return;
    }
    const auto old = active_tab_;
    const unsigned survivor = split_ ? panes_[active_tab_ == panes_[0] ? 1 : 0] : 0;
    split_ = false;
    switch_tab(survivor);
    tabs_[old - 1].reset();
    sync_terminal_size();
    tab_notice_ = N_("Tab closed; other shells keep running");
}
void App::draw_tabs(ps5::demo::Canvas &c) noexcept
{
    unsigned free = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        const auto r = ui::tab_button(i);
        if (i && !tabs_[i - 1])
        {
            free = free ? free : i;
            continue;
        }
        auto &connection = i ? tabs_[i - 1]->connection : connection_;
        const bool front = i == active_tab_;
        c.rounded(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h), 10,
                  front      ? raised
                  : hover(r) ? hover_bg
                             : surface);
        if (front)
            c.rounded(to_unsigned(r.x + 14), to_unsigned(r.y + r.h - 5), to_unsigned(r.w - 28), 3,
                      1, cyan);
        char title[24];
        std::snprintf(title, sizeof title, "%u %s%s", i + 1,
                      connection.environment() == Connection::Environment::linux_guest ? "Linux"
                                                                                       : "PS5",
                      connection.failed() ? " !" : "");
        c.text(to_unsigned(r.x + 14), to_unsigned(r.y + 15), title, 2,
               connection.failed() ? amber
               : front             ? text
                                   : muted);
        if (front && i)
        {
            const auto close = ui::close_tab_button(i);
            draw_icon(c, Icon::close, to_unsigned(close.x + 8), to_unsigned(close.y + 14),
                      hover(close) ? text : muted);
        }
    }
    if (free)
        label_button(c, ui::new_tab_button(free), "", 2, text, Icon::plus);
    struct Action
    {
        const ui::Rect &rect;
        std::string_view label;
        Icon icon;
    };
    const Action actions[] = {{ui::tools_button, tr("Tools"), Icon::tools},
                              {ui::keyboard_button, tr("Keyboard"), Icon::keyboard},
                              {ui::split_button, split_ ? tr("Unsplit") : tr("Split"), Icon::split},
                              {ui::interrupt_button, tr("Stop"), Icon::stop},
                              {ui::reconnect_button, tr("Restart shell"), Icon::restart}};
    unsigned style = 4; // One size for the whole row.
    for (const auto &action : actions)
        style = std::min(style == 4 ? 4U : style, fitting(action.label, action.rect.w - 58, style));
    for (const auto &action : actions)
        label_button(c, action.rect, action.label, style, text, action.icon);
}

// ---- Linux environments ----------------------------------------------------
// Base, Alpine and Ubuntu (tooling/subsystem/guest/overlay/usr/bin/ps5term-env). Opening one
// starts a new tab whose program is `ps5term-env open <name>`, so an install shows its
// download and unpacking right there, and `exit` ends just that tab.

namespace
{
using ui::EnvButton;
constexpr const char *environment_open_command[linux_environment_count] = {
    nullptr, "ps5term-env open alpine", "ps5term-env open ubuntu"};
constexpr const char *environment_default_command[linux_environment_count] = {
    "ps5term-env default base", "ps5term-env default alpine", "ps5term-env default ubuntu"};
constexpr const char *environment_remove_command[linux_environment_count] = {
    nullptr, "ps5term-env remove alpine", "ps5term-env remove ubuntu"};
// Top to bottom, left to right, as drawn.
constexpr EnvButton environment_order[] = {
    EnvButton::toggle_linux,   EnvButton::default_base,  EnvButton::open_alpine,
    EnvButton::default_alpine, EnvButton::remove_alpine, EnvButton::open_ubuntu,
    EnvButton::default_ubuntu, EnvButton::remove_ubuntu, EnvButton::grow_1,
    EnvButton::grow_2,         EnvButton::grow_4,        EnvButton::delete_backup,
    EnvButton::delete_disk,    EnvButton::back};
constexpr unsigned grow_mib[] = {1024, 2048, 4096};
struct EnvironmentButton
{
    unsigned environment; // LinuxEnvironment index, or linux_environment_count
    enum
    {
        open,
        make_default,
        remove,
        grow,
        other
    } kind;
    unsigned grow_index;
};
EnvironmentButton describe(EnvButton button) noexcept
{
    switch (button)
    {
    case EnvButton::default_base:
        return {0, EnvironmentButton::make_default, 0};
    case EnvButton::open_alpine:
        return {1, EnvironmentButton::open, 0};
    case EnvButton::default_alpine:
        return {1, EnvironmentButton::make_default, 0};
    case EnvButton::remove_alpine:
        return {1, EnvironmentButton::remove, 0};
    case EnvButton::open_ubuntu:
        return {2, EnvironmentButton::open, 0};
    case EnvButton::default_ubuntu:
        return {2, EnvironmentButton::make_default, 0};
    case EnvButton::remove_ubuntu:
        return {2, EnvironmentButton::remove, 0};
    case EnvButton::grow_1:
        return {linux_environment_count, EnvironmentButton::grow, 0};
    case EnvButton::grow_2:
        return {linux_environment_count, EnvironmentButton::grow, 1};
    case EnvButton::grow_4:
        return {linux_environment_count, EnvironmentButton::grow, 2};
    default:
        return {linux_environment_count, EnvironmentButton::other, 0};
    }
}
} // namespace

void App::storage_status(char *out, std::size_t size) const noexcept
{
    out[0] = '\0';
    if (connection_.storage_busy())
        i18n::format(out, size, trc("Expanding storage: %u%% (keep app open)"),
                     connection_.storage_progress());
    else if (storage_requested_ && connection_.storage_error() == ENOSPC)
        i18n::format(out, size, "%s",
                     trc("Not enough free space on the PS5 to grow the Linux disk"));
    else if (storage_requested_ && connection_.storage_error())
        i18n::format(out, size, trc("Expansion failed (%d): backup kept if created"),
                     connection_.storage_error());
    else if (storage_requested_ &&
             connection_.environment() != Connection::Environment::linux_guest)
        i18n::format(out, size, trc("%u MiB ready; start Linux to finish filesystem growth"),
                     connection_.storage_mib());
}
void App::refresh_storage_sizes() noexcept
{
    storage_disk_mib_ = connection_.storage_mib();
    storage_backup_mib_ = connection_.storage_backup_mib();
    storage_checked_at_ = now_;
}
void App::open_environments() noexcept
{
    refresh_storage_sizes();
    environments_open_ = true;
    environments_focus_ = EnvButton::open_alpine;
    environments_refresh_ = true;
    environment_retry_at_ = 0;
    environment_message_[0] = '\0';
    environment_armed_ = EnvButton::none;
}
void App::environment_say(const char *message, bool problem) noexcept
{
    std::snprintf(environment_message_.data(), environment_message_.size(), "%s", message);
    environment_problem_ = problem;
}
bool App::environment_shown(EnvButton button) const noexcept
{
    const auto info = describe(button);
    switch (info.kind)
    {
    case EnvironmentButton::open:
        return true;
    case EnvironmentButton::make_default:
        return environments_.known && environments_.installed[info.environment] &&
               environments_.default_environment != static_cast<LinuxEnvironment>(info.environment);
    case EnvironmentButton::remove:
        return environments_.known && environments_.installed[info.environment];
    case EnvironmentButton::grow:
        return platform::LinuxSubsystem::persistence_available() && storage_disk_mib_ != 0 &&
               storage_disk_mib_ < grow_mib[info.grow_index];
    case EnvironmentButton::other:
        break;
    }
    if (button == EnvButton::delete_backup)
        return storage_backup_mib_ != 0 && !connection_.storage_busy();
    if (button == EnvButton::delete_disk)
        return storage_disk_mib_ != 0 && !connection_.storage_busy();
    return button != EnvButton::toggle_linux || Connection::linux_available();
}
void App::move_environment_focus(int direction) noexcept
{
    constexpr unsigned count = sizeof environment_order / sizeof *environment_order;
    unsigned at = 0;
    while (at < count && environment_order[at] != environments_focus_)
        ++at;
    for (unsigned step = 0; step < count; ++step)
    {
        at = (at + (direction < 0 ? count - 1 : 1U)) % count;
        if (environment_shown(environment_order[at]))
        {
            environments_focus_ = environment_order[at];
            return;
        }
    }
}
void App::environments_key(Key k, char ch) noexcept
{
    if (k == Key::tab || k == Key::down || k == Key::right || k == Key::backtab || k == Key::up ||
        k == Key::left)
    {
        if (!environment_shown(environments_focus_))
            environments_focus_ = EnvButton::back;
        move_environment_focus((k == Key::backtab || k == Key::up || k == Key::left) ? -1 : 1);
        focus_visible_ = true;
    }
    else if (k == Key::escape || k == Key::backspace)
        environments_open_ = false;
    else if (k == Key::enter || (k == Key::character && ch == ' '))
    {
        if (environment_shown(environments_focus_))
            environment_action(environments_focus_);
    }
}
void App::environments_controller(std::uint32_t p) noexcept
{
    if (p & 0x2000) // Circle
    {
        environments_open_ = false;
        return;
    }
    if (p & (0x0010 | 0x0080)) // D-pad up / left
        environments_key(Key::up, 0);
    if (p & (0x0040 | 0x0020)) // D-pad down / right
        environments_key(Key::down, 0);
    if (p & 0x4000) // Cross
        environments_key(Key::enter, 0);
}
void App::environments_click() noexcept
{
    const auto button = ui::env_button_at(pointer_.x, pointer_.y);
    if (button == EnvButton::none || !environment_shown(button))
        return;
    focus_visible_ = false;
    environment_action(button);
}
bool App::open_environment_tab(LinuxEnvironment environment) noexcept
{
    const auto index = static_cast<unsigned>(environment);
    auto *peer = &connection_.guest_agent();
    if (!index || index >= linux_environment_count)
        return false;
    if (!peer->alive())
    {
        tab_notice_ = N_("Linux is starting or stopped; retry New tab when ready");
        environment_say(tab_notice_, true);
        return false;
    }
    for (unsigned i = 0; i < tabs_.size(); ++i)
    {
        if (tabs_[i])
            continue;
        auto tab = std::unique_ptr<Tab>(new (std::nothrow) Tab(
            model().rows(), model().columns(), peer, environment_open_command[index]));
        if (!tab || !tab->model.healthy())
        {
            tab_notice_ = N_("Cannot allocate a terminal tab");
            environment_say(tab_notice_, true);
            return false;
        }
        theme_model(tab->model);
        tabs_[i] = std::move(tab);
        switch_tab(i + 1);
        tab_notice_ = N_("exit leaves it. Restart shell opens it again.");
        return true;
    }
    tab_notice_ = N_("Four tabs maximum. Close a tab before opening another.");
    environment_say(tab_notice_, true);
    return false;
}
bool App::start_environment_job(EnvironmentJob job, const char *command) noexcept
{
    auto &agent = connection_.guest_agent();
    if (environment_job_ == EnvironmentJob::change ||
        (environment_job_ != EnvironmentJob::none && job != EnvironmentJob::change))
    {
        if (job == EnvironmentJob::change)
            environment_say(trc("Wait for the current change to finish"), true);
        return false;
    }
    if (environment_job_ != EnvironmentJob::none)
    {
        // A background refresh never makes the user wait: drop it; it runs again afterwards.
        agent.close(environment_handle_);
        environment_job_ = EnvironmentJob::none;
        environment_handle_ = 0;
        environments_refresh_ = true;
    }
    const int handle = agent.alive() ? agent.open(80, 24, "dumb", command, false) : 0;
    if (!handle)
    {
        if (job == EnvironmentJob::change)
            environment_say(
                agent.alive()
                    ? trc("No Linux shell is free. Close a tab or an SSH session, then use Restart "
                          "shell.")
                    : trc("Linux is stopped or starting. When it is ready, use Restart shell."),
                true);
        return false;
    }
    agent.finish_input(handle);
    environment_job_ = job;
    environment_handle_ = handle;
    environment_output_size_ = 0;
    // Generous for an emulated CPU (removing Ubuntu deletes thousands of files), but never
    // for ever: a guest that stops answering must not hold a session slot.
    environment_job_deadline_ = now_ + (job == EnvironmentJob::change  ? 1800000000ULL
                                        : job == EnvironmentJob::sizes ? 300000000ULL
                                                                       : 60000000ULL);
    return true;
}
void App::finish_environment_job(int status) noexcept
{
    const auto job = environment_job_;
    environment_job_ = EnvironmentJob::none;
    environment_handle_ = 0;
    const std::string_view output(environment_output_.data(), environment_output_size_);
    if (job == EnvironmentJob::list || job == EnvironmentJob::sizes)
    {
        if (status != 0 || !parse_linux_environments(output, environments_))
            environment_retry_at_ = now_ + 5000000;
        else if (job == EnvironmentJob::sizes)
            environment_sizes_known_ = true;
        return;
    }
    environments_refresh_ = true;
    const auto info = describe(static_cast<EnvButton>(environment_change_));
    const char *title = linux_environment_info(
                            static_cast<LinuxEnvironment>(
                                info.environment < linux_environment_count ? info.environment : 0))
                            .title;
    char line[200];
    if (status == 0)
    {
        if (info.kind == EnvironmentButton::remove)
            i18n::format(line, sizeof line, trc("%s removed"), title);
        else
            i18n::format(line, sizeof line, trc("New Linux tabs now open in %s"), title);
        environment_say(line);
        return;
    }
    // The guest's own reason (English, like all program output): its last line.
    auto text = output;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
        text.remove_suffix(1);
    if (const auto newline = text.find_last_of('\n'); newline != std::string_view::npos)
        text.remove_prefix(newline + 1);
    if (text.empty())
        i18n::format(line, sizeof line, trc("The change failed (status %d)"), status);
    else
        std::snprintf(line, sizeof line, "%.*s",
                      static_cast<int>(std::min<std::size_t>(text.size(), 160)), text.data());
    environment_say(line, true);
}
void App::tick_environments() noexcept
{
    if (environments_open_ && now_ - storage_checked_at_ >= 1000000)
        refresh_storage_sizes();
    // Its button went away (made default, removed, grown, deleted): focus must stay visible.
    if (environments_open_ && !environment_shown(environments_focus_))
        move_environment_focus(1);
    auto &agent = connection_.guest_agent();
    const bool running = connection_.environment() == Connection::Environment::linux_guest &&
                         !connection_.failed() && agent.alive();
    if (!running)
    {
        // Stopping Linux ends every agent session; nothing is known until it runs again.
        if (environment_job_ != EnvironmentJob::none)
        {
            // The session is gone, but its slot is ours until closed.
            agent.close(environment_handle_);
            environment_job_ = EnvironmentJob::none;
            environment_handle_ = 0;
        }
        environments_.known = false;
        return;
    }
    if (environment_job_ != EnvironmentJob::none)
    {
        char bytes[512];
        for (std::size_t got; (got = agent.read(environment_handle_, bytes, sizeof bytes));)
        {
            const auto room = environment_output_.size() - environment_output_size_;
            const auto keep = std::min(got, room);
            std::memcpy(environment_output_.data() + environment_output_size_, bytes, keep);
            environment_output_size_ += keep;
        }
        int status = 0;
        const auto state = agent.state(environment_handle_, &status);
        if (state == platform::GuestAgent::State::exited ||
            state == platform::GuestAgent::State::gone)
        {
            agent.close(environment_handle_);
            finish_environment_job(state == platform::GuestAgent::State::gone ? -1 : status);
        }
        else if (now_ >= environment_job_deadline_)
        {
            agent.close(environment_handle_);
            environment_output_size_ = 0;
            finish_environment_job(-1);
        }
        return;
    }
    if (!environments_open_ || now_ < environment_retry_at_)
        return;
    if ((environments_refresh_ || !environments_.known) &&
        start_environment_job(EnvironmentJob::list, "ps5term-env list --json"))
    {
        environments_refresh_ = false;
        environment_sizes_known_ = false;
    }
    else if (environments_.known && !environment_sizes_known_)
        start_environment_job(EnvironmentJob::sizes, "ps5term-env list --json --sizes");
}
void App::environment_action(EnvButton button) noexcept
{
    environments_focus_ = button;
    const auto info = describe(button);
    const bool running = connection_.environment() == Connection::Environment::linux_guest;
    // A second press within five seconds confirms what deletes or interrupts.
    const auto confirm = [this, button](const char *question)
    {
        if (environment_armed_ == button && now_ < environment_armed_until_)
        {
            environment_armed_ = EnvButton::none;
            return true;
        }
        environment_armed_ = button;
        environment_armed_until_ = now_ + 5000000;
        environment_say(question);
        return false;
    };
    char line[200];
    switch (info.kind)
    {
    case EnvironmentButton::open:
    {
        const auto &about = linux_environment_info(static_cast<LinuxEnvironment>(info.environment));
        if (connection_.storage_busy())
        {
            environment_say(trc("Wait for the Linux disk to finish growing"), true);
            return;
        }
        const auto free_mib =
            (environments_.disk_kib - std::min(environments_.disk_kib, environments_.used_kib)) /
            1024;
        if (environments_.known && !environments_.installed[info.environment] &&
            free_mib < about.need_mib)
        {
            i18n::format(line, sizeof line,
                         trc("%s needs %u MiB free on the Linux disk and %u MiB are free: grow "
                             "storage below"),
                         about.title, about.need_mib, static_cast<unsigned>(free_mib));
            environment_say(line, true);
            return;
        }
        if (!running || !connection_.guest_agent().alive())
        {
            switch_tab(0);
            if (!running)
            {
                if (!connection_.select_environment(Connection::Environment::linux_guest))
                {
                    environment_say(trc("Cannot start Linux"), true);
                    return;
                }
                reset_terminal();
            }
            pending_environment_ = true;
            pending_environment_name_ = static_cast<LinuxEnvironment>(info.environment);
            environment_ready_at_ = 0;
            close_settings();
            return;
        }
        if (environment_job_ == EnvironmentJob::change)
        {
            // Never open an environment while it may be the one being removed.
            environment_say(trc("Wait for the current change to finish"), true);
            return;
        }
        if (open_environment_tab(static_cast<LinuxEnvironment>(info.environment)))
            close_settings();
        return;
    }
    case EnvironmentButton::make_default:
        if (environments_.default_environment == static_cast<LinuxEnvironment>(info.environment))
            return;
        if (start_environment_job(EnvironmentJob::change,
                                  environment_default_command[info.environment]))
        {
            environment_change_ = static_cast<unsigned>(button);
            environment_say(trc("Working..."));
        }
        return;
    case EnvironmentButton::remove:
        i18n::format(line, sizeof line,
                     trc("Press Remove again to delete %s and everything installed in it"),
                     linux_environment_info(static_cast<LinuxEnvironment>(info.environment)).title);
        if (!confirm(line))
            return;
        if (start_environment_job(EnvironmentJob::change,
                                  environment_remove_command[info.environment]))
        {
            environment_change_ = static_cast<unsigned>(button);
            environment_say(trc("Working..."));
        }
        return;
    case EnvironmentButton::grow:
    {
        const unsigned mib = grow_mib[info.grow_index];
        if (running)
        {
            environment_say(trc("Stop Linux first: the disk grows while Linux is stopped"), true);
            return;
        }
        i18n::format(line, sizeof line,
                     trc("Press again to grow the Linux disk to %u GiB. It keeps a backup, so "
                         "the PS5 needs about %u GiB free."),
                     mib / 1024, (mib + connection_.storage_mib() + 1023) / 1024);
        if (!confirm(line))
            return;
        if (connection_.expand_linux_storage(mib))
        {
            storage_requested_ = true;
            storage_result_ = "";
            environment_message_[0] = '\0';
        }
        else
            environment_say(trc("Cannot expand: stop Linux or wait for the current expansion"),
                            true);
        return;
    }
    case EnvironmentButton::other:
        break;
    }
    if (button == EnvButton::delete_backup)
    {
        i18n::format(line, sizeof line,
                     trc("Press again to delete the backup of the Linux disk (%u MiB)"),
                     storage_backup_mib_);
        if (!confirm(line))
            return;
        if (const int error = connection_.delete_linux_backup())
        {
            i18n::format(line, sizeof line, trc("Cannot delete it (error %d)"), error);
            environment_say(line, true);
        }
        else
            environment_say(trc("Backup deleted"));
        refresh_storage_sizes();
        move_environment_focus(1);
    }
    else if (button == EnvButton::delete_disk)
    {
        if (running)
        {
            environment_say(trc("Stop Linux first to delete its disk"), true);
            return;
        }
        if (!confirm(trc("Press again to delete the Linux disk: every environment and all files "
                         "in /mnt/data are lost")))
            return;
        if (const int error = connection_.delete_linux_storage())
        {
            i18n::format(line, sizeof line, trc("Cannot delete it (error %d)"), error);
            environment_say(line, true);
        }
        else
        {
            storage_requested_ = false;
            environment_say(trc("Linux disk deleted. Starting Linux makes a new, empty one."));
        }
        refresh_storage_sizes();
        move_environment_focus(1);
    }
    else if (button == EnvButton::back)
        environments_open_ = false;
    else if (button == EnvButton::toggle_linux)
    {
        if (!running && connection_.storage_busy())
        {
            environment_say(trc("Wait for the Linux disk to finish growing"), true);
            return;
        }
        if (running && !confirm(trc("Press Stop Linux again to stop: Linux shells and linux@ SSH "
                                    "sessions end.")))
            return;
        switch_tab(0);
        if (connection_.select_environment(running ? Connection::Environment::console
                                                   : Connection::Environment::linux_guest))
        {
            reset_terminal();
            environments_.known = false;
            environments_refresh_ = true;
            environment_message_[0] = '\0';
        }
    }
}
void App::draw_environments(ps5::demo::Canvas &c) noexcept
{
    backdrop(c);
    title_bar(c, tr("Alpine, Ubuntu and disk space"));
    const bool running = connection_.environment() == Connection::Environment::linux_guest;
    const auto say = [&](int x, int y, std::string_view words, int width, Color color)
    { c.text(to_unsigned(x), to_unsigned(y), words, fitting(words, width), color); };
    say(84, 104,
        tr("Each one is a Linux distribution with its own packages, kept on the Linux disk."), 1270,
        muted);
    say(84, 140,
        running ? tr(connection_.status())
                : tr("Linux is stopped. Open starts it; Make default and Remove need it running."),
        1270, muted);
    if (Connection::linux_available())
        label_button(c, ui::env_linux_switch, running ? tr("Stop Linux") : tr("Start Linux"), 4,
                     text, running ? Icon::stop : Icon::linux);

    card(c, 64, 186, 1792, 430);
    c.text(96, 208, tr("Linux systems"), 4, cyan);
    char line[200];
    for (unsigned i = 0; i < linux_environment_count; ++i)
    {
        const auto environment = static_cast<LinuxEnvironment>(i);
        const auto &info = linux_environment_info(environment);
        const int y = ui::env_row_y(i);
        c.text(96, to_unsigned(y + 6), info.title, 3, text);
        say(96, y + 46, tr(info.about), 920, muted);
        const bool is_default =
            environments_.known && environments_.default_environment == environment;
        if (i == 0)
            std::snprintf(line, sizeof line, "%s", trc("Built in"));
        else if (!environments_.known)
            line[0] = '\0';
        else if (environments_.installed[i] && !environments_.kib[i])
            std::snprintf(line, sizeof line, "%s", trc("Installed"));
        else if (environments_.installed[i])
            i18n::format(line, sizeof line, trc("Installed, %u MiB"),
                         static_cast<unsigned>((environments_.kib[i] + 1023) / 1024));
        else
            i18n::format(line, sizeof line, trc("Not installed: needs %u MiB"), info.need_mib);
        say(420, y + 10, line, 330, i == 0 || environments_.installed[i] ? cyan : muted);
        if (is_default)
            say(760, y + 10, tr("Default: new tabs open here"), 270, cyan);
        if (i > 0)
            label_button(c, ui::env_open(i),
                         environments_.known && !environments_.installed[i] ? tr("Install and open")
                                                                            : tr("Open"),
                         4, text);
        const auto default_button = i == 0   ? EnvButton::default_base
                                    : i == 1 ? EnvButton::default_alpine
                                             : EnvButton::default_ubuntu;
        if (environment_shown(default_button))
            label_button(c, ui::env_default(i), tr("Make default"), 4, text);
        if (i > 0 &&
            environment_shown(i == 1 ? EnvButton::remove_alpine : EnvButton::remove_ubuntu))
            label_button(c, ui::env_remove(i), tr("Remove..."), 4, red);
    }

    card(c, 64, 632, 1792, 212);
    c.text(96, 650, tr("Disk space"), 4, cyan);
    unsigned disk = storage_disk_mib_;
    if (!disk && environments_.known)
        disk = static_cast<unsigned>(environments_.disk_kib / 1024);
    if (environments_.known && environments_.disk_kib)
        i18n::format(
            line, sizeof line, trc("Linux disk: %u MiB, %u MiB used, %u MiB free"), disk,
            static_cast<unsigned>(environments_.used_kib / 1024),
            static_cast<unsigned>((environments_.disk_kib -
                                   std::min(environments_.disk_kib, environments_.used_kib)) /
                                  1024));
    else if (disk)
        i18n::format(line, sizeof line, trc("Linux disk: %u MiB"), disk);
    else
        std::snprintf(line, sizeof line, "%s",
                      trc("The Linux disk is created the first time Linux starts."));
    say(96, 688, line, 1728, muted);
    constexpr const char *grow_label[] = {N_("Grow to 1 GiB"), N_("Grow to 2 GiB"),
                                          N_("Grow to 4 GiB")};
    const EnvButton grow_button[] = {EnvButton::grow_1, EnvButton::grow_2, EnvButton::grow_4};
    for (unsigned i = 0; i < 3; ++i)
        if (environment_shown(grow_button[i]))
            label_button(c, ui::env_grow(i), tr(grow_label[i]), 4, running ? muted : text);
    if (environment_shown(EnvButton::delete_backup))
    {
        i18n::format(line, sizeof line, trc("Delete backup (%u MiB)"), storage_backup_mib_);
        label_button(c, ui::env_delete_backup, line, 4, red);
    }
    if (environment_shown(EnvButton::delete_disk))
        label_button(c, ui::env_delete_disk, tr("Delete Linux disk..."), 4, running ? muted : red);
    char storage[160];
    storage_status(storage, sizeof storage);
    say(1010, 742,
        storage[0] ? std::string_view(storage)
                   : tr("Growing keeps a backup; Linux must be stopped."),
        814, storage[0] ? cyan : muted);

    const bool armed = environment_armed_ != EnvButton::none && now_ < environment_armed_until_;
    if (environment_message_[0])
        say(84, 862, environment_message_.data(), 1772,
            armed                  ? amber
            : environment_problem_ ? red
                                   : cyan);
    if (platform::LinuxSubsystem::network_available())
    {
        // Ports opened into Linux: the list is the owner's, changed with linux-port.
        LinuxPort ports[LinuxPorts::limit];
        unsigned listening = 0;
        const unsigned count = connection_.linux_open_ports(ports, LinuxPorts::limit, listening);
        char open[120] = "", refused[120] = "";
        for (unsigned i = 0; i < count; ++i)
        {
            char *list = (listening >> i) & 1U ? open : refused;
            const auto used = std::strlen(list);
            if (ports[i].host == ports[i].guest)
                std::snprintf(list + used, 120 - used, "%s%s%u", used ? ", " : "",
                              ports[i].udp ? "udp " : "", ports[i].host);
            else
                std::snprintf(list + used, 120 - used, "%s%s%u>%u", used ? ", " : "",
                              ports[i].udp ? "udp " : "", ports[i].host, ports[i].guest);
        }
        if (refused[0])
        {
            i18n::format(line, sizeof line, trc("Ports not opened (in use on the PS5): %s"),
                         refused);
            say(84, 906, line, 1772, amber);
        }
        else if (open[0])
        {
            i18n::format(line, sizeof line, trc("Ports open into Linux: %s"), open);
            say(84, 906, line, 1772, cyan);
        }
        else
            say(84, 906,
                tr("To reach a server in Linux from your network, open a port: linux-port add "
                   "8080 in the built-in shell."),
                1772, muted);
    }
    label_button(c, ui::help_back, tr("Back to Settings"), 4, text);
    if (last_input_ == InputKind::controller)
        key_hints(c, 84, 1018,
                  {{"D-pad", tr("Choose")},
                   {"Cross", tr("Open")},
                   {"Circle", tr("Back")},
                   {"Options", tr("Close Settings")}});
    else if (last_input_ == InputKind::keyboard)
        key_hints(c, 84, 1018, {{"Tab", tr("Choose")}, {"Enter", tr("Open")}, {"Esc", tr("Back")}});
    else
        key_hints(c, 84, 1018, {{"", tr("Click a button; right-click goes back")}});
}
} // namespace term
