// PS5Term - keys and buttons the user can change. GPL-3.0-or-later
#include "key_bindings.hpp"
#include "small_file.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace term;
using Action = KeyBindings::Action;
using Role = KeyBindings::Role;
using Assigned = KeyBindings::Assigned;
namespace
{
Key last = Key::character;
int calls = 0;
void record(Key key, char)
{
    last = key;
    ++calls;
}
Key press(unsigned usage, unsigned mods)
{
    bool caps = false;
    calls = 0;
    translate_key(usage, mods, caps, record);
    assert(calls == 1);
    return last;
}
std::string named(const KeyBindings &keys, std::string_view text, bool buttons = true)
{
    char out[400];
    bool missing;
    return {out, keys.rename(text, buttons, out, sizeof out, missing)};
}
std::string name(Chord chord)
{
    char out[KeyBindings::name_size];
    return std::string(KeyBindings::name(chord, out));
}
} // namespace
int main()
{
    char pattern[] = "/tmp/ps5term-keys-XXXXXX";
    const std::string root = mkdtemp(pattern), path = root + "/keys";
    KeyBindings keys(root.c_str(), path.c_str());
    assert(!keys.changed());
    // Names, both ways round the file, and what may be used.
    assert(name({19, 3}) == "Ctrl+Shift+P" && name({44, 5}) == "Ctrl+Alt+Space");
    assert(name({67, 2}) == "Shift+F10" && name({69, 0}) == "F12" &&
           name({47, 7}) == "Ctrl+Alt+Shift+[");
    assert(KeyBindings::usable({4, 6}) && KeyBindings::usable({64, 0}));
    assert(!KeyBindings::usable({4, 0}) && !KeyBindings::usable({4, 1}));  // a, Ctrl+A: the shell's
    assert(!KeyBindings::usable({30, 3}) && KeyBindings::usable({34, 3})); // tab 1; 5 is free
    assert(!KeyBindings::usable({40, 3}) && !KeyBindings::usable({79, 3})); // Enter, an arrow
    // A free key: the old one no longer works, and nothing else moved.
    assert(keys.assign(Action::tools, {5, 5}) == Assigned::done); // Ctrl+Alt+B
    assert(keys.assign(Action::tools, {4, 1}) == Assigned::refused);
    use_key_bindings(&keys);
    assert(press(5, 0x05) == Key::tools && press(5, 0x50) == Key::tools); // left or right keys
    assert(press(19, 0x03) == Key::control);
    // One that is taken: the two change places.
    assert(keys.assign(Action::copy, {25, 3}) == Assigned::swapped);
    assert(press(25, 0x03) == Key::copy && press(6, 0x03) == Key::paste);
    assert(keys.assign(Action::copy, {25, 3}) == Assigned::done); // its own again
    // A function key given to an action no longer reaches a program; the others still do.
    assert(keys.assign(Action::new_tab, {66, 0}) == Assigned::done);
    assert(press(66, 0) == Key::new_tab && press(65, 0) == Key::function);
    // Buttons: a swap, and the state seen through it. Others pass as they are.
    assert(keys.assign(Role::run, 0x1000) == Assigned::swapped);
    assert(keys.button(Role::run) == 0x1000 && keys.button(Role::keyboard) == 0x0200);
    assert(keys.translate(0x1000) == 0x0200 && keys.translate(0x0200) == 0x1000);
    assert(keys.translate(0x4000 | 0x2000 | 0x0100 | 0x0008 | 0x00f0) ==
           (0x4000 | 0x2000 | 0x0100 | 0x0008 | 0x00f0));
    assert(keys.assign(Role::run, 0x2000) == Assigned::refused); // Circle stays
    // Hints: every changed name, in one pass, only as whole words, buttons only where asked.
    assert(named(keys, "Tools (Ctrl+Shift+P)") == "Tools (Ctrl+Alt+B)");
    assert(named(keys, "Triangle Keyboard   R2 Run   L2+Circle Interrupt") ==
           "R2 Keyboard   Triangle Run   L2+Circle Interrupt");
    assert(named(keys, "Triangle: keyboard", false) == "Triangle: keyboard");
    assert(named(keys, "Ctrl+Shift+Space select, Ctrl+Shift+V paste, Ctrl+Shift+T/W/1-4 tabs") ==
           "Ctrl+Shift+Space select, Ctrl+Shift+C paste, F9, Ctrl+Shift+W, Ctrl+Shift+1-4 tabs");
    assert(named(KeyBindings(), "Ctrl+Shift+T/W/1-4 tabs, R2 Run") ==
           "Ctrl+Shift+T/W/1-4 tabs, R2 Run");
    char small[8];
    bool missing;
    assert(keys.rename("Tools (Ctrl+Shift+P)", true, small, sizeof small, missing) == 8 &&
           !missing);
    keys.rename("Nothing here", true, small, sizeof small, missing);
    assert(missing);
    // The file: written, read back the same, and only what changed is in it.
    assert(keys.store());
    KeyBindings again(root.c_str(), path.c_str());
    again.load();
    for (unsigned i = 0; i < KeyBindings::actions; ++i)
        assert(again.chord(static_cast<Action>(i)) == keys.chord(static_cast<Action>(i)));
    for (unsigned i = 0; i < KeyBindings::roles; ++i)
        assert(again.button(static_cast<Role>(i)) == keys.button(static_cast<Role>(i)));
    char bytes[2048];
    std::string text(bytes,
                     static_cast<std::size_t>(small_file::read(path.c_str(), bytes, sizeof bytes)));
    assert(text == "key tools Ctrl+Alt+B\nkey copy Ctrl+Shift+V\nkey paste Ctrl+Shift+C\n"
                   "key new-tab F9\nbutton keyboard R2\nbutton run Triangle\n");
    // A longer round of swaps comes back the same too.
    keys.reset();
    keys.assign(Role::menu, 0x0400);
    keys.assign(Role::earlier, 0x0800);
    keys.assign(Role::later, 0x8000);
    keys.assign(Action::menu, {22, 3});
    keys.assign(Action::tools, {67, 2});
    assert(keys.store());
    again.load();
    for (unsigned i = 0; i < KeyBindings::actions; ++i)
        assert(again.chord(static_cast<Action>(i)) == keys.chord(static_cast<Action>(i)));
    for (unsigned i = 0; i < KeyBindings::roles; ++i)
        assert(again.button(static_cast<Role>(i)) == keys.button(static_cast<Role>(i)));
    // Damaged lines are skipped, and no two actions can end up on one key.
    assert(small_file::replace(
        root.c_str(), path.c_str(),
        "key tools Q\nkey nothing F9\nbutton run Circle\nkey\nkey find\n\x01\xff\n"
        "key find F7\nkey copy F7\nbutton run R9\nkey tools Ctrl+Shift+1"));
    again.load();
    assert(again.chord(Action::copy) == (Chord{64, 0}) &&
           again.chord(Action::search) == (Chord{6, 3}));
    assert(again.chord(Action::tools) == (Chord{19, 3}) && again.button(Role::run) == 0x0200);
    // Waiting for a key: it is caught, not acted on; Esc is itself; modifiers do not count.
    capture_key(true);
    assert(press(19, 0x44) == Key::captured && captured_key() == (Chord{19, 4}));
    assert(press(41, 0) == Key::escape);
    bool caps = false;
    calls = 0;
    translate_key(57, 0, caps, record);
    assert(!calls && !caps);
    capture_key(false);
    use_key_bindings(nullptr);
    assert(press(19, 0x03) == Key::tools && press(67, 0x02) == Key::menu);
    std::system(("rm -rf " + root).c_str());
    std::puts(
        "PASS: keys and buttons: change, swap, refuse, names, hints, file, waiting for a key");
}
