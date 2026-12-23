// PS5Term - which key and which controller button does what. GPL-3.0-or-later
//
// The app's own shortcuts and seven controller buttons can be changed (Settings > Keys and
// buttons). A key or button always belongs to exactly one action: giving it to another makes
// the two change places, so nothing is ever left without one. Kept in /data/ps5term/keys, one
// "key tools Ctrl+Shift+P" or "button run R2" a line, only what differs from the defaults.
#pragma once
#include "input.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace term
{
// A key with its modifiers: control 1, shift 2, alt 4 (left and right alike).
struct Chord
{
    unsigned char usage = 0, modifiers = 0; // USB HID usage
    bool operator==(const Chord &) const noexcept = default;
};
class KeyBindings
{
  public:
    enum class Action : unsigned char
    {
        tools,
        saved_commands,
        menu,
        settings,
        toggle_keyboard,
        search,
        select_text,
        copy,
        paste,
        new_tab,
        close_tab,
        toggle_split,
        focus_pane
    };
    static constexpr unsigned actions = 13;
    // What a button does in the terminal. Lists and Settings keep the usual buttons.
    enum class Role : unsigned char
    {
        menu,
        keyboard,
        run,
        erase,
        earlier,
        later,
        shift
    };
    static constexpr unsigned roles = 7;
    static constexpr std::size_t name_size = 24;

    KeyBindings() noexcept
    {
        reset();
    }
    explicit KeyBindings(const char *directory, const char *path) noexcept
        : directory_(directory), path_(path)
    {
        reset();
    }
    void load() noexcept; // the defaults, then the file; lines it cannot use are skipped
    bool store() const noexcept;
    void reset() noexcept;
    bool changed() const noexcept;

    Chord chord(Action action) const noexcept
    {
        return chords_[static_cast<unsigned>(action)];
    }
    std::uint32_t button(Role role) const noexcept; // its bit in the controller's state
    // Two of Ctrl, Shift and Alt with a character key, or a function key; not the keys that
    // always show a tab (Ctrl+Shift+1-4).
    static bool usable(Chord chord) noexcept;
    enum class Assigned
    {
        done,
        swapped, // another action had it, and has this one's now
        refused
    };
    Assigned assign(Action action, Chord chord) noexcept;
    Assigned assign(Role role, std::uint32_t button) noexcept;
    // The action for a key press, if it is one of these.
    bool find(Chord chord, Key &key) const noexcept;
    // Controller state with every button standing for what it does, as if none had changed.
    std::uint32_t translate(std::uint32_t buttons) const noexcept;

    static std::string_view name(Chord chord, char (&out)[name_size]) noexcept;
    static std::string_view button_name(std::uint32_t button) noexcept;
    // `text` with the names of the default keys (and buttons) replaced by the current ones.
    // Returns the size written; `missing` tells that text names none of the changed ones.
    std::size_t rename(std::string_view text, bool buttons, char *out, std::size_t capacity,
                       bool &missing) const noexcept;

  private:
    const char *directory_ = "/data/ps5term", *path_ = "/data/ps5term/keys";
    std::array<Chord, actions> chords_{};
    std::array<unsigned char, roles> buttons_{}; // index into the default buttons
};
// The table translate_key() uses; the defaults until this is called.
void use_key_bindings(const KeyBindings *bindings) noexcept;
// While on, the next key press is not acted on: it arrives as Key::captured (Esc as itself).
void capture_key(bool on) noexcept;
Chord captured_key() noexcept;
} // namespace term
