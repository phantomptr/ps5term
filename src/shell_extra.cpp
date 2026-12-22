// PS5Term - built-in shell commands beyond the file and text basics. GPL-3.0-or-later
#include "builtin_shell.hpp"
#include "qr.hpp"
#include <cstdio>
#include <cstring>
namespace term
{
bool BuiltinShell::extra_command(std::string_view cmd, int argc, char **argv) noexcept
{
    if (cmd == "qr")
    {
        // qr TEXT...: the words joined by spaces, or a pipe's text without its last newline.
        char text[qr::max_text + 1];
        std::size_t size = 0;
        bool fits = true;
        if (argc > 1)
        {
            for (int i = 1; i < argc && fits; ++i)
            {
                const auto length = std::strlen(argv[i]);
                fits = size + length + (i > 1) <= qr::max_text;
                if (!fits)
                    break;
                if (i > 1)
                    text[size++] = ' ';
                std::memcpy(text + size, argv[i], length);
                size += length;
            }
        }
        else if (has_stdin())
        {
            auto input = pipe_input();
            while (!input.empty() && (input.back() == '\n' || input.back() == '\r'))
                input.remove_suffix(1);
            fits = input.size() <= qr::max_text;
            if (fits)
            {
                std::memcpy(text, input.data(), input.size());
                size = input.size();
            }
        }
        else
        {
            usage("qr TEXT (or: command | qr)");
            return true;
        }
        qr::Code code;
        if (!fits || !size || !qr::encode({text, size}, code))
        {
            diagnostic(size || !fits ? "qr: the text is too long for a QR code (271 bytes)\n"
                                     : "qr: nothing to show\n",
                       1);
            return true;
        }
        auto *art = buffer(slot_file); // Shells run on several threads: no shared scratch.
        if (art)
            append({art, qr::terminal_art(code, art, qr::art_capacity)});
        finish();
        return true;
    }
    return false;
}
} // namespace term
