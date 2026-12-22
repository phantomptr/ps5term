// PS5Term - built-in shell commands beyond the file and text basics. GPL-3.0-or-later
#include "builtin_shell.hpp"
#include "build_info.hpp"
#include "linux_ports.hpp"
#include "platform/console_info.hpp"
#include "qr.hpp"
#include "small_file.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
namespace term
{
bool BuiltinShell::extra_command(std::string_view cmd, int argc, char **argv) noexcept
{
    if (cmd == "report")
    {
        // report: what a compatibility report needs, ready to paste: the app's version and
        // build, then the console's facts. Nothing personal: no names, addresses or serials.
        if (argc > 1)
        {
            usage("report");
            return true;
        }
        char line[160];
        std::snprintf(line, sizeof line, "PS5Term:   %s (build %.16s)\n", version, build_id);
        append(line);
        system_command("sysinfo", 1, argv);
        return true;
    }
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
            if (wait_for_input())
                return true;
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
    if (cmd == "notify")
    {
        // notify TEXT...: a pop-up on the PS5's own screen.
        char text[512];
        std::size_t size = 0;
        for (int i = 1; i < argc; ++i)
        {
            const auto length = std::strlen(argv[i]);
            if (size + length + 1 >= sizeof text)
            {
                diagnostic("notify: the text is too long (500 bytes)\n", 1);
                return true;
            }
            if (i > 1)
                text[size++] = ' ';
            std::memcpy(text + size, argv[i], length);
            size += length;
        }
        if (!size)
        {
            usage("notify TEXT");
            return true;
        }
        if (!platform::notify({text, size}))
        {
            diagnostic("notify: the PS5 did not accept the notification\n", 1);
            return true;
        }
        finish();
        return true;
    }
    if (cmd == "games" &&
        !(argc == 2 && std::strcmp(argv[1], "--all") == 0)) // --all: the titles tool
    {
        // games: titles this app can see, id and name. Folders named like a title id under
        // the places titles live; names from each title's param.json. The app's sandbox
        // hides the internal drive's /user, so that means homebrew and extended storage.
        if (argc > 1)
        {
            usage("games");
            return true;
        }
        // Tests point this at a made-up tree; on the console it is unset.
        const char *root = env_get("PS5TERM_ROOT");
        if (!root)
            root = "";
        static constexpr std::string_view folders =
            "/user/app /mnt/ext0/user/app /mnt/ext1/user/app /data/homebrew";
        std::unique_ptr<platform::DirectoryCursor> cursor(new (std::nothrow)
                                                              platform::DirectoryCursor);
        auto *json = buffer(slot_file);
        if (!cursor || !json)
        {
            io_error_ = ENOMEM;
            finish();
            return true;
        }
        unsigned found = 0, opened = 0;
        for (std::size_t at = 0; at < folders.size();)
        {
            auto end = folders.find(' ', at);
            if (end == std::string_view::npos)
                end = folders.size();
            char folder[1100];
            std::snprintf(folder, sizeof folder, "%s%.*s", root, static_cast<int>(end - at),
                          folders.data() + at);
            at = end + 1;
            if (!cursor->open(folder))
                continue;
            ++opened;
            std::string_view name;
            while (cursor->next(name) == platform::DirectoryStep::entry && found < 2000)
            {
                if (!platform::title_id(name))
                    continue;
                char id[10];
                std::memcpy(id, name.data(), 9);
                id[9] = 0;
                char title[160] = "";
                // The name: the system's copy of the title's details, or the title's own.
                char candidate[1300];
                for (unsigned which = 0; which < 3 && !title[0]; ++which)
                {
                    if (which == 0)
                        std::snprintf(candidate, sizeof candidate, "%s/user/appmeta/%s/param.json",
                                      root, id);
                    else if (which == 1)
                        std::snprintf(candidate, sizeof candidate,
                                      "%s/system_data/priv/appmeta/%s/param.json", root, id);
                    else
                        std::snprintf(candidate, sizeof candidate, "%s/%s/sce_sys/param.json",
                                      folder, id);
                    const auto size = small_file::read(candidate, json, 256 * 1024);
                    if (size > 0)
                        platform::title_name({json, static_cast<std::size_t>(size)}, title,
                                             sizeof title);
                }
                char line[200];
                std::snprintf(line, sizeof line, "%s  %s\n", id, title[0] ? title : "(no name)");
                append(line);
                ++found;
            }
            cursor->close();
        }
        if (!opened)
        {
            diagnostic("games: no folder of titles is readable from this app\n", 1);
            return true;
        }
        if (!found)
            append("No titles found.\n");
        finish();
        return true;
    }
    if (cmd == "linux-port")
    {
        // linux-port                              the list
        // linux-port add [udp] PS5-PORT [LINUX-PORT]   open a PS5 port to a server in Linux
        // linux-port remove [udp] PS5-PORT
        // The list is read when Linux starts. Linux cannot see or change it.
        const char *root = env_get("PS5TERM_ROOT"); // tests only
        char directory[1100], file[1200];
        std::snprintf(directory, sizeof directory, "%s/data/ps5term/linux", root ? root : "");
        std::snprintf(file, sizeof file, "%s/ports", directory);
        LinuxPorts ports(directory, file);
        ports.load();
        char line[200];
        if (argc == 1 || (argc == 2 && std::strcmp(argv[1], "list") == 0))
        {
            if (!ports.count())
                append("No ports are open into Linux. Open one: linux-port add 8080\n");
            for (std::size_t i = 0; i < ports.count(); ++i)
            {
                const auto port = ports.at(i);
                std::snprintf(line, sizeof line, "%s  PS5 %u -> Linux %u\n",
                              port.udp ? "udp" : "tcp", port.host, port.guest);
                append(line);
            }
            finish();
            return true;
        }
        const bool adding = std::strcmp(argv[1], "add") == 0;
        if ((!adding && std::strcmp(argv[1], "remove") != 0) || argc < 3 || argc > 5)
        {
            usage("linux-port [list] | add [udp] PS5-PORT [LINUX-PORT] | remove [udp] PS5-PORT");
            return true;
        }
        char text[64];
        std::size_t size = 0;
        for (int i = 2; i < argc; ++i)
            size += static_cast<std::size_t>(std::snprintf(text + size, sizeof text - size,
                                                           "%s%.15s", i > 2 ? " " : "", argv[i]));
        LinuxPort port;
        if (!LinuxPorts::parse({text, size}, port))
        {
            diagnostic("linux-port: a PS5 port is 1024-65535 and not 2222 (PS5Term's SSH); a "
                       "Linux port is 1-65535\n",
                       2);
            return true;
        }
        using Result = LinuxPorts::Result;
        const auto result = adding ? ports.add(port) : ports.remove(port.host, port.udp);
        const char *problem = result == Result::duplicate ? "that PS5 port is already open"
                              : result == Result::full    ? "eight ports are open: remove one first"
                              : result == Result::missing ? "that PS5 port is not open"
                              : result == Result::failed  ? "cannot save in /data/ps5term/linux"
                              : result == Result::invalid ? "not a usable port"
                                                          : nullptr;
        if (problem)
        {
            std::snprintf(line, sizeof line, "linux-port: %s\n", problem);
            diagnostic(line, 1);
            return true;
        }
        if (adding)
            std::snprintf(line, sizeof line,
                          "Open: %s PS5 %u -> Linux %u, from the next time Linux starts.\n"
                          "Anyone on your network can then reach that Linux server.\n",
                          port.udp ? "udp" : "tcp", port.host, port.guest);
        else
            std::snprintf(line, sizeof line,
                          "Closed: %s PS5 %u, from the next time Linux starts.\n",
                          port.udp ? "udp" : "tcp", port.host);
        append(line);
        finish();
        return true;
    }
    return false;
}
} // namespace term
