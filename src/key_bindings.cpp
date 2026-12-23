// PS5Term - which key and which controller button does what. GPL-3.0-or-later
#include "key_bindings.hpp"
#include "small_file.hpp"
#include <cstdio>
#include <cstring>
namespace term
{
namespace
{
constexpr unsigned char control = 1, shift = 2, alt = 4, control_shift = control | shift;
constexpr unsigned char function_1 = 58, function_12 = 69, space = 44;
// Switches, not tables of pointers: the native converter cannot place those.
constexpr Chord default_chord(unsigned action) noexcept
{
    using Action = KeyBindings::Action;
    switch (static_cast<Action>(action))
    {
    case Action::tools:
        return {19, control_shift}; // P
    case Action::saved_commands:
        return {16, control_shift}; // M
    case Action::menu:
        return {67, shift}; // F10
    case Action::settings:
        return {22, control_shift}; // S
    case Action::toggle_keyboard:
        return {14, control_shift}; // K
    case Action::search:
        return {9, control_shift}; // F
    case Action::select_text:
        return {space, control_shift};
    case Action::copy:
        return {6, control_shift}; // C
    case Action::paste:
        return {25, control_shift}; // V
    case Action::new_tab:
        return {23, control_shift}; // T
    case Action::close_tab:
        return {26, control_shift}; // W
    case Action::toggle_split:
        return {8, control_shift}; // E
    case Action::focus_pane:
        return {18, control_shift}; // O
    }
    return {};
}
constexpr Key key_of(unsigned action) noexcept
{
    using Action = KeyBindings::Action;
    switch (static_cast<Action>(action))
    {
    case Action::tools:
        return Key::tools;
    case Action::saved_commands:
        return Key::saved_commands;
    case Action::menu:
        return Key::menu;
    case Action::settings:
        return Key::settings;
    case Action::toggle_keyboard:
        return Key::toggle_keyboard;
    case Action::search:
        return Key::search;
    case Action::select_text:
        return Key::select_text;
    case Action::copy:
        return Key::copy;
    case Action::paste:
        return Key::paste;
    case Action::new_tab:
        return Key::new_tab;
    case Action::close_tab:
        return Key::close_tab;
    case Action::toggle_split:
        return Key::toggle_split;
    case Action::focus_pane:
        return Key::focus_pane;
    }
    return Key::escape;
}
constexpr std::string_view action_word(unsigned action) noexcept // in the file
{
    using Action = KeyBindings::Action;
    switch (static_cast<Action>(action))
    {
    case Action::tools:
        return "tools";
    case Action::saved_commands:
        return "saved-commands";
    case Action::menu:
        return "menu";
    case Action::settings:
        return "settings";
    case Action::toggle_keyboard:
        return "keyboard";
    case Action::search:
        return "find";
    case Action::select_text:
        return "select";
    case Action::copy:
        return "copy";
    case Action::paste:
        return "paste";
    case Action::new_tab:
        return "new-tab";
    case Action::close_tab:
        return "close-tab";
    case Action::toggle_split:
        return "split";
    case Action::focus_pane:
        return "other-pane";
    }
    return {};
}
constexpr std::string_view role_word(unsigned role) noexcept
{
    using Role = KeyBindings::Role;
    switch (static_cast<Role>(role))
    {
    case Role::menu:
        return "menu";
    case Role::keyboard:
        return "keyboard";
    case Role::run:
        return "run";
    case Role::erase:
        return "delete";
    case Role::earlier:
        return "earlier-line";
    case Role::later:
        return "later-line";
    case Role::shift:
        return "shift";
    }
    return {};
}
// By role: L3, Triangle, R2, Square, L1, R1, R3.
constexpr std::uint32_t default_buttons[KeyBindings::roles] = {0x0002, 0x1000, 0x0200, 0x8000,
                                                               0x0400, 0x0800, 0x0004};
constexpr std::string_view button_word(unsigned index) noexcept
{
    switch (index)
    {
    case 0:
        return "L3";
    case 1:
        return "Triangle";
    case 2:
        return "R2";
    case 3:
        return "Square";
    case 4:
        return "L1";
    case 5:
        return "R1";
    case 6:
        return "R3";
    default:
        return {};
    }
}
bool word_character(char ch) noexcept
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}
// `word` at text[at], not as part of a longer word.
bool word_at(std::string_view text, std::size_t at, std::string_view word) noexcept
{
    return !word.empty() && text.substr(at, word.size()) == word &&
           (!at || (!word_character(text[at - 1]) && text[at - 1] != '+')) &&
           (at + word.size() == text.size() || !word_character(text[at + word.size()]));
}
bool parse(std::string_view text, Chord &out) noexcept
{
    out = {};
    const auto take = [&text](std::string_view word)
    {
        if (text.substr(0, word.size()) != word)
            return false;
        text.remove_prefix(word.size());
        return true;
    };
    if (take("Ctrl+"))
        out.modifiers |= control;
    if (take("Alt+"))
        out.modifiers |= alt;
    if (take("Shift+"))
        out.modifiers |= shift;
    // Every key that can be used, by the name it is shown with.
    for (unsigned usage = 4; usage <= function_12; ++usage)
    {
        char name[KeyBindings::name_size];
        if (KeyBindings::name({static_cast<unsigned char>(usage), 0}, name) == text)
        {
            out.usage = static_cast<unsigned char>(usage);
            return true;
        }
    }
    return false;
}
const KeyBindings default_bindings;
const KeyBindings *active = &default_bindings;
bool capturing = false;
Chord captured{};
} // namespace
void KeyBindings::reset() noexcept
{
    for (unsigned i = 0; i < actions; ++i)
        chords_[i] = default_chord(i);
    for (unsigned i = 0; i < roles; ++i)
        buttons_[i] = static_cast<unsigned char>(i);
}
bool KeyBindings::changed() const noexcept
{
    for (unsigned i = 0; i < actions; ++i)
        if (chords_[i] != default_chord(i))
            return true;
    for (unsigned i = 0; i < roles; ++i)
        if (buttons_[i] != i)
            return true;
    return false;
}
std::uint32_t KeyBindings::button(Role role) const noexcept
{
    return default_buttons[buttons_[static_cast<unsigned>(role)]];
}
bool KeyBindings::usable(Chord chord) noexcept
{
    if (chord.usage >= function_1 && chord.usage <= function_12)
        return true;
    const bool character = (chord.usage >= 4 && chord.usage <= 39) ||
                           (chord.usage >= space && chord.usage <= 56 && chord.usage != 50);
    const unsigned held = (chord.modifiers & control ? 1U : 0U) +
                          (chord.modifiers & shift ? 1U : 0U) + (chord.modifiers & alt ? 1U : 0U);
    const bool tab = chord.modifiers == control_shift && chord.usage >= 30 && chord.usage <= 33;
    return character && held >= 2 && !tab;
}
KeyBindings::Assigned KeyBindings::assign(Action action, Chord chord) noexcept
{
    if (!usable(chord))
        return Assigned::refused;
    auto &mine = chords_[static_cast<unsigned>(action)];
    auto result = Assigned::done;
    for (auto &other : chords_)
        if (&other != &mine && other == chord)
        {
            other = mine;
            result = Assigned::swapped;
        }
    mine = chord;
    return result;
}
KeyBindings::Assigned KeyBindings::assign(Role role, std::uint32_t button) noexcept
{
    for (unsigned index = 0; index < roles; ++index)
    {
        if (default_buttons[index] != button)
            continue;
        auto &mine = buttons_[static_cast<unsigned>(role)];
        auto result = Assigned::done;
        for (auto &other : buttons_)
            if (&other != &mine && other == index)
            {
                other = mine;
                result = Assigned::swapped;
            }
        mine = static_cast<unsigned char>(index);
        return result;
    }
    return Assigned::refused;
}
bool KeyBindings::find(Chord chord, Key &key) const noexcept
{
    for (unsigned i = 0; i < actions; ++i)
        if (chords_[i] == chord)
        {
            key = key_of(i);
            return true;
        }
    return false;
}
std::uint32_t KeyBindings::translate(std::uint32_t buttons) const noexcept
{
    std::uint32_t out = buttons;
    for (const auto bit : default_buttons)
        out &= ~bit;
    for (unsigned role = 0; role < roles; ++role)
        if (buttons & default_buttons[buttons_[role]])
            out |= default_buttons[role];
    return out;
}
std::string_view KeyBindings::name(Chord chord, char (&out)[name_size]) noexcept
{
    char key[8] = "?";
    if (chord.usage == space)
        std::snprintf(key, sizeof key, "Space");
    else if (chord.usage >= function_1 && chord.usage <= function_12)
        std::snprintf(key, sizeof key, "F%u", chord.usage - function_1 + 1U);
    else if (const char ch = hid_character(chord.usage, 0, true); ch > ' ')
        std::snprintf(key, sizeof key, "%c", ch);
    const int size = std::snprintf(
        out, sizeof out, "%s%s%s%s", chord.modifiers & control ? "Ctrl+" : "",
        chord.modifiers & alt ? "Alt+" : "", chord.modifiers & shift ? "Shift+" : "", key);
    return {out, static_cast<std::size_t>(size)};
}
std::string_view KeyBindings::button_name(std::uint32_t button) noexcept
{
    for (unsigned i = 0; i < roles; ++i)
        if (default_buttons[i] == button)
            return button_word(i);
    return {};
}
std::size_t KeyBindings::rename(std::string_view text, bool buttons, char *out,
                                std::size_t capacity, bool &missing) const noexcept
{
    std::size_t size = 0;
    missing = true;
    const auto put = [&](std::string_view piece)
    {
        const auto room = capacity - size;
        const auto count = piece.size() < room ? piece.size() : room;
        std::memcpy(out + size, piece.data(), count);
        size += count;
    };
    // One pass, so that two that changed places are not changed back.
    for (std::size_t at = 0; at < text.size();)
    {
        char now[name_size], before[name_size];
        std::size_t used = 0;
        // "Ctrl+Shift+T/W/1-4 tabs": three shortcuts written as one.
        constexpr std::string_view tabs = "Ctrl+Shift+T/W/1-4";
        const auto opens = chord(Action::new_tab), closes = chord(Action::close_tab);
        if (word_at(text, at, tabs) &&
            (opens != default_chord(static_cast<unsigned>(Action::new_tab)) ||
             closes != default_chord(static_cast<unsigned>(Action::close_tab))))
        {
            put(name(opens, now));
            put(", ");
            put(name(closes, now));
            put(", Ctrl+Shift+1-4");
            used = tabs.size();
        }
        else if (word_at(text, at, tabs))
        {
            put(tabs);
            at += tabs.size();
            continue;
        }
        for (unsigned i = 0; i < actions && !used; ++i)
            if (chords_[i] != default_chord(i) && word_at(text, at, name(default_chord(i), before)))
            {
                put(name(chords_[i], now));
                used = name(default_chord(i), before).size();
            }
        for (unsigned i = 0; buttons && i < roles && !used; ++i)
            if (buttons_[i] != i && word_at(text, at, button_word(i)))
            {
                put(button_word(buttons_[i]));
                used = button_word(i).size();
            }
        if (used)
            missing = false;
        else
            put(text.substr(at, used = 1));
        at += used;
    }
    return size;
}
void KeyBindings::load() noexcept
{
    reset();
    char bytes[2048];
    const auto size = small_file::read(path_, bytes, sizeof bytes);
    std::string_view rest(bytes, size > 0 ? static_cast<std::size_t>(size) : 0);
    while (!rest.empty())
    {
        const auto end = rest.find('\n');
        auto line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        const bool key = line.substr(0, 4) == "key ";
        if (!key && line.substr(0, 7) != "button ")
            continue;
        line.remove_prefix(key ? 4 : 7);
        const auto gap = line.find(' ');
        if (gap == std::string_view::npos)
            continue;
        const auto word = line.substr(0, gap), value = line.substr(gap + 1);
        Chord chord;
        for (unsigned i = 0; key && i < actions; ++i)
            if (action_word(i) == word && parse(value, chord))
                assign(static_cast<Action>(i), chord);
        for (unsigned i = 0; !key && i < roles; ++i)
            for (unsigned b = 0; b < roles; ++b)
                if (role_word(i) == word && button_word(b) == value)
                    assign(static_cast<Role>(i), default_buttons[b]);
    }
}
bool KeyBindings::store() const noexcept
{
    char bytes[2048];
    std::size_t size = 0;
    const auto line = [&](const char *kind, std::string_view word, std::string_view value)
    {
        const int wrote = std::snprintf(bytes + size, sizeof bytes - size, "%s %.*s %.*s\n", kind,
                                        static_cast<int>(word.size()), word.data(),
                                        static_cast<int>(value.size()), value.data());
        if (wrote > 0 && static_cast<std::size_t>(wrote) < sizeof bytes - size)
            size += static_cast<std::size_t>(wrote);
    };
    char text[name_size];
    for (unsigned i = 0; i < actions; ++i)
        if (chords_[i] != default_chord(i))
            line("key", action_word(i), name(chords_[i], text));
    for (unsigned i = 0; i < roles; ++i)
        if (buttons_[i] != i)
            line("button", role_word(i), button_word(buttons_[i]));
    return small_file::replace(directory_, path_, {bytes, size});
}
void use_key_bindings(const KeyBindings *bindings) noexcept
{
    active = bindings ? bindings : &default_bindings;
}
void capture_key(bool on) noexcept
{
    capturing = on;
}
Chord captured_key() noexcept
{
    return captured;
}
bool bound_key(unsigned usage, unsigned modifiers, KeyHandler callback) noexcept
{
    const auto held =
        static_cast<unsigned char>((modifiers & 0x11 ? control : 0) |
                                   (modifiers & 0x22 ? shift : 0) | (modifiers & 0x44 ? alt : 0));
    const Chord chord{static_cast<unsigned char>(usage), held};
    if (capturing)
    {
        if (usage >= 224 || usage == 57) // a modifier by itself, Caps Lock: still waiting
            return true;
        captured = chord;
        callback(usage == 41 ? Key::escape : Key::captured, 0);
        return true;
    }
    Key key;
    if (!active->find(chord, key))
        return false;
    callback(key, 0);
    return true;
}
} // namespace term
