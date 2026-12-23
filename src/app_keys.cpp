// PS5Term - Settings > Keys and buttons. GPL-3.0-or-later
//
// Two lists: the app's keyboard shortcuts and the controller buttons that work in the
// terminal. Choose one, then press what it should be. What is taken changes places
// (key_bindings.hpp), Esc or Circle leaves it as it was, and every hint on screen follows.
#include "app.hpp"
#include "app_style.hpp"
#include <cstring>
namespace term
{
using namespace style;
namespace
{
using Action = KeyBindings::Action;
using Role = KeyBindings::Role;
constexpr unsigned first_button = KeyBindings::actions,
                   restore_row = first_button + KeyBindings::roles, back_row = restore_row + 1,
                   key_rows = back_row + 1;
constexpr std::uint64_t wait_window = 10000000, notice_window = 6000000;
constexpr std::string_view label(unsigned row) noexcept
{
    if (row < first_button)
        switch (static_cast<Action>(row))
        {
        case Action::tools:
            return N_("Tools");
        case Action::saved_commands:
            return N_("Saved commands");
        case Action::menu:
            return N_("Actions menu");
        case Action::settings:
            return N_("Settings");
        case Action::toggle_keyboard:
            return N_("Keyboard");
        case Action::search:
            return N_("Find text");
        case Action::select_text:
            return N_("Select text");
        case Action::copy:
            return N_("Copy");
        case Action::paste:
            return N_("Paste");
        case Action::new_tab:
            return N_("New tab");
        case Action::close_tab:
            return N_("Close tab");
        case Action::toggle_split:
            return N_("Split / unsplit");
        case Action::focus_pane:
            return N_("Focus other pane");
        }
    switch (static_cast<Role>(row - first_button))
    {
    case Role::menu:
        return N_("Actions menu");
    case Role::keyboard:
        return N_("Keyboard");
    case Role::run:
        return N_("Run");
    case Role::erase:
        return N_("Delete");
    case Role::earlier:
        return N_("Earlier line");
    case Role::later:
        return N_("Later line");
    case Role::shift:
        return N_("Shift");
    }
    return {};
}
} // namespace
// A hint with the current keys in it. Some languages are drawn as whole sentences made ahead
// of time, which a new key name cannot be put into: there a button's own word is kept and the
// key follows it, and a longer hint is shown in English.
std::string_view App::hint(std::string_view english, bool buttons) const noexcept
{
    static char ring[8][400];
    static unsigned next = 0;
    const auto translated = tr(english);
    if (!keys_changed_)
        return translated;
    auto &out = ring[next++ % 8];
    bool missing;
    std::size_t size = keys_.rename(english, buttons, out, sizeof out, missing);
    if (missing || translated == english)
        return missing ? translated : std::string_view(out, size);
    char local[sizeof out];
    bool absent;
    const auto local_size = keys_.rename(translated, buttons, local, sizeof local, absent);
    if (!absent)
    {
        std::memcpy(out, local, local_size);
        return {out, local_size};
    }
    // "Tools (Ctrl+Shift+P)": the word, translated, and what is in the brackets.
    const std::string_view renamed(out, size);
    const auto open = renamed.rfind(" (");
    if (open != std::string_view::npos && renamed.back() == ')')
    {
        const auto word = tr(english.substr(0, open));
        const auto rest = renamed.substr(open);
        if (word != english.substr(0, open) && word.size() + rest.size() < sizeof local)
        {
            std::memcpy(local, word.data(), word.size());
            std::memcpy(local + word.size(), rest.data(), rest.size());
            size = word.size() + rest.size();
            std::memcpy(out, local, size);
        }
    }
    return {out, size};
}
void App::load_keys() noexcept
{
    keys_.load();
    keys_changed_ = keys_.changed();
    use_key_bindings(&keys_);
}
void App::open_keys() noexcept
{
    keys_open_ = true;
    keys_focus_ = last_input_ == InputKind::controller ? first_button : 0;
    keys_waiting_ = false;
    keys_notice_ = "";
}
void App::close_keys() noexcept
{
    stop_waiting();
    keys_open_ = false;
}
void App::stop_waiting() noexcept
{
    keys_waiting_ = false;
    capture_key(false);
}
void App::keys_say(const char *notice, bool problem) noexcept
{
    keys_notice_ = notice;
    keys_problem_ = problem;
    keys_until_ = now_ + notice_window;
}
void App::keys_activate(unsigned row) noexcept
{
    stop_waiting();
    keys_notice_ = "";
    if (row < restore_row)
    {
        keys_waiting_ = true;
        keys_until_ = now_ + wait_window;
        capture_key(row < first_button);
    }
    else if (row == restore_row)
    {
        keys_.reset();
        keys_changed_ = false;
        const bool stored = keys_.store();
        keys_say(stored ? N_("Defaults restored") : N_("Cannot save in /data/ps5term"), !stored);
    }
    else if (row == back_row)
        close_keys();
}
void App::keys_assigned(KeyBindings::Assigned result) noexcept
{
    stop_waiting();
    if (result == KeyBindings::Assigned::refused)
    {
        keys_say(N_("Not that one: use two of Ctrl, Shift and Alt with a key, or F1-F12"), true);
        return;
    }
    keys_changed_ = keys_.changed();
    if (!keys_.store())
        keys_say(N_("Cannot save in /data/ps5term"), true);
    else
        keys_say(result == KeyBindings::Assigned::swapped
                     ? N_("Saved. That one was taken, so the two swapped")
                     : N_("Saved"),
                 false);
}
void App::keys_move(int direction, bool across) noexcept
{
    constexpr unsigned left = KeyBindings::actions, right = KeyBindings::roles;
    if (across) // Between the lists, on the same line where there is one.
    {
        if (keys_focus_ < left)
            keys_focus_ = first_button + (keys_focus_ < right ? keys_focus_ : right - 1);
        else if (keys_focus_ < restore_row)
            keys_focus_ -= first_button;
        return;
    }
    keys_focus_ = (keys_focus_ + (direction < 0 ? key_rows - 1 : 1U)) % key_rows;
}
void App::keys_key(Key k, char ch) noexcept
{
    focus_visible_ = true;
    if (keys_waiting_)
    {
        if (k == Key::captured && keys_focus_ < first_button)
            keys_assigned(keys_.assign(static_cast<Action>(keys_focus_), captured_key()));
        else if (k == Key::escape)
            stop_waiting();
        return; // Waiting for a button: other keys do nothing.
    }
    if (k == Key::escape || k == Key::backspace)
        close_keys();
    else if (k == Key::left || k == Key::right)
        keys_move(0, true);
    else if (k == Key::up || k == Key::backtab)
        keys_move(-1, false);
    else if (k == Key::down || k == Key::tab)
        keys_move(1, false);
    else if (k == Key::enter || (k == Key::character && ch == ' '))
        keys_activate(keys_focus_);
}
void App::keys_controller(std::uint32_t p) noexcept
{
    if (!p)
        return;
    focus_visible_ = true;
    if (keys_waiting_)
    {
        if (p & 0x2000) // Circle
            stop_waiting();
        else if (keys_focus_ >= first_button)
            for (unsigned i = 0; i < KeyBindings::roles; ++i)
            {
                const auto button = KeyBindings().button(static_cast<Role>(i));
                if (p & button)
                {
                    keys_assigned(
                        keys_.assign(static_cast<Role>(keys_focus_ - first_button), button));
                    return;
                }
            }
        return;
    }
    if (p & 0x2000)
        close_keys();
    else if (p & 0x4000)
        keys_activate(keys_focus_);
    else if (p & 0x0010)
        keys_move(-1, false);
    else if (p & 0x0040)
        keys_move(1, false);
    else if (p & 0x00a0)
        keys_move(0, true);
}
void App::keys_click() noexcept
{
    stop_waiting(); // A click anywhere else gives up waiting.
    focus_visible_ = false;
    for (unsigned row = 0; row < key_rows; ++row)
        if (ui::keys_row(row).contains(pointer_.x, pointer_.y))
        {
            keys_focus_ = row;
            keys_activate(row);
            return;
        }
}
void App::draw_keys(ps5::demo::Canvas &c) noexcept
{
    c.clear(bg);
    c.text(84, 70, ">_", 3, cyan);
    c.text(174, 70, tr("PS5Term / Keys and buttons"), 3, text);
    c.rectangle(64, 132, 1100, 700, surface);
    c.rectangle(1184, 132, 672, 700, surface);
    c.text(96, 154, tr("KEYBOARD"), 2, muted);
    c.text(1216, 154, tr("CONTROLLER, IN THE TERMINAL"), 2, muted);
    const KeyBindings first;
    const bool pointing = pointer_shown_.alpha(now_) != 0;
    for (unsigned row = 0; row < restore_row; ++row)
    {
        const auto r = ui::keys_row(row);
        const bool waiting = keys_waiting_ && row == keys_focus_;
        const bool lit = pointing ? hover(r) : focus_visible_ && row == keys_focus_;
        if (lit || waiting)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h),
                        hover_bg);
        if ((lit && !pointing) || waiting)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), 4, to_unsigned(r.h),
                        waiting ? amber : cyan);
        c.text(to_unsigned(r.x + 20), to_unsigned(r.y + 12), tr(label(row)), 2, text);
        char name[KeyBindings::name_size];
        std::string_view value;
        bool own;
        if (row < first_button)
        {
            const auto chord = keys_.chord(static_cast<Action>(row));
            value = KeyBindings::name(chord, name);
            own = chord != first.chord(static_cast<Action>(row));
        }
        else
        {
            const auto role = static_cast<Role>(row - first_button);
            value = KeyBindings::button_name(keys_.button(role));
            own = keys_.button(role) != first.button(role);
        }
        const unsigned at = to_unsigned(r.x + (row < first_button ? 620 : 380));
        c.text(at, to_unsigned(r.y + 12), waiting ? "..." : value, 2,
               waiting ? amber
               : own   ? cyan
                       : muted);
    }
    // What always stays: nobody can lock themselves out.
    c.text(1216, 566, tr("Options, Cross, Circle, L2 and the"), 2, muted);
    c.text(1216, 594, tr("D-pad always stay as they are."), 2, muted);
    const auto button = [&](unsigned row, std::string_view words)
    {
        const auto r = ui::keys_row(row);
        const bool lit = pointing ? hover(r) : focus_visible_ && row == keys_focus_;
        if (lit)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), to_unsigned(r.w), to_unsigned(r.h),
                        hover_bg);
        if (lit && !pointing)
            c.rectangle(to_unsigned(r.x), to_unsigned(r.y), 4, to_unsigned(r.h), cyan);
        c.text(to_unsigned(r.x + 20), to_unsigned(r.y + 12), words, 2, lit ? text : cyan);
    };
    button(restore_row, tr("Restore defaults"));
    button(back_row, pick(tr("Back to Settings (Esc)"), tr("Back to Settings"),
                          tr("Back to Settings (Circle)")));
    if (keys_waiting_)
        c.text(84, 862,
               keys_focus_ < first_button
                   ? tr("Press the new keys on a keyboard. Esc or Circle cancels.")
                   : tr("Press the new button on the controller. Esc or Circle cancels."),
               2, amber);
    else if (*keys_notice_ && now_ < keys_until_)
        c.text(84, 862, tr(keys_notice_), 2, keys_problem_ ? red : cyan);
    else
        c.text(84, 862,
               tr("Choose one, then press its new key. If that one is taken, the two swap."), 2,
               muted);
    c.text(84, 1056,
           pick(tr("Tab / arrows: focus   Enter: activate   Esc: back"),
                tr("Click a control; right-click goes back"),
                tr("D-pad: focus   Cross: activate   Circle: back   Options: close Settings")),
           1, muted);
}
} // namespace term
