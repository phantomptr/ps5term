// PS5Term - built-in shell commands beyond the file and text basics. GPL-3.0-or-later
#include "builtin_shell.hpp"
#include "build_info.hpp"
#include "linux_ports.hpp"
#include "platform/console_info.hpp"
#include "platform/system_info.hpp"
#include "qr.hpp"
#include "small_file.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <ctime>
namespace term
{
namespace
{
// "1.5G", "512M", "40K": powers of 1024, one decimal below 10.
void human(std::uint64_t bytes, char *out, std::size_t capacity) noexcept
{
    const char *units = "BKMGTP";
    double value = static_cast<double>(bytes);
    while (value >= 1024 && units[1])
    {
        value /= 1024;
        ++units;
    }
    if (*units == 'B')
        std::snprintf(out, capacity, "%.0fB", value);
    else
        std::snprintf(out, capacity, value < 10 ? "%.1f%c" : "%.0f%c", value, *units);
}
} // namespace
// One frame of top: a summary, then the processes that used the most CPU since the last
// frame (the largest in memory on the first). In a terminal the screen is cleared and the
// next frame follows in two seconds; into a pipe or a file there is one frame.
void BuiltinShell::monitor_frame(std::uint64_t now_ms) noexcept
{
    constexpr std::size_t capacity = 1024, shown = 16;
    std::unique_ptr<platform::ProcessRecord[]> records(new (std::nothrow)
                                                           platform::ProcessRecord[capacity]);
    std::unique_ptr<MonitorSample[]> current(new (std::nothrow) MonitorSample[capacity]);
    std::unique_ptr<std::uint32_t[]> used(new (std::nothrow) std::uint32_t[capacity]);
    if (!records || !current || !used)
    {
        io_error_ = ENOMEM;
        finish();
        return;
    }
    platform::ProcessSnapshot snapshot;
    snapshot.records = records.get();
    snapshot.capacity = capacity;
    platform::snapshot_processes(snapshot);
    if (snapshot.error)
    {
        error(snapshot.error);
        return;
    }
    const bool live = interactive_ && !piping_ && redir_fd_ < 0 && pipeline_.count <= 1;
    const auto count = snapshot.parsed.count;
    const auto elapsed_ms = monitor_previous_ && now_ms > monitor_last_ms_
                                ? now_ms - monitor_last_ms_
                                : 0;
    // CPU used since the last frame, in tenths of a percent of one core.
    for (std::size_t i = 0; i < count; ++i)
    {
        current[i] = {records[i].pid, records[i].runtime_us};
        used[i] = 0;
        if (!elapsed_ms)
            continue;
        for (std::size_t j = 0; j < monitor_previous_count_; ++j)
            if (monitor_previous_[j].pid == records[i].pid)
            {
                const auto before = monitor_previous_[j].runtime_us;
                if (records[i].runtime_us > before)
                    used[i] = static_cast<std::uint32_t>((records[i].runtime_us - before) /
                                                         elapsed_ms);
                break;
            }
    }
    platform::SystemFacts facts;
    platform::collect_system_facts(facts);
    const std::uint64_t page = facts.page_size ? facts.page_size : 4096;
    char line[200], up[64], total[16], free_text[16];
    platform::format_uptime(facts.boot_seconds, facts.now_seconds, up, sizeof up);
    if (live)
        append("\033[H\033[2J");
    std::snprintf(line, sizeof line, "up %s, %d CPUs, %zu processes\n", up, facts.cpus, count);
    append(line);
    platform::format_bytes(facts.physical_bytes, total, sizeof total);
    if (facts.free_known)
    {
        platform::format_bytes(facts.free_bytes, free_text, sizeof free_text);
        std::snprintf(line, sizeof line, "Memory: %s, %s free", total, free_text);
    }
    else
        std::snprintf(line, sizeof line, "Memory: %s", total);
    append(line);
    const auto t = platform::temperatures();
    if (t.cpu_known)
    {
        std::snprintf(line, sizeof line, "   CPU %d C", t.cpu);
        append(line);
    }
    if (t.soc_known)
    {
        std::snprintf(line, sizeof line, "   SoC %d C", t.soc);
        append(line);
    }
    append("\n\n  PID   CPU%    RSS       TIME COMMAND\n");
    const bool trusted = snapshot.layout == platform::LayoutCheck::verified;
    // The top few by selection: CPU used, then memory. No sort of the whole list.
    for (std::size_t row = 0; row < shown && row < count; ++row)
    {
        std::size_t best = capacity;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (records[i].pid < 0)
                continue; // already shown
            if (best == capacity || used[i] > used[best] ||
                (used[i] == used[best] && records[i].rss_pages > records[best].rss_pages))
                best = i;
        }
        if (best == capacity)
            break;
        const auto &r = records[best];
        char rss[16], time_text[24];
        platform::format_bytes(r.rss_pages * page, rss, sizeof rss);
        const unsigned long long seconds = r.runtime_us / 1000000;
        std::snprintf(time_text, sizeof time_text, "%llu:%02llu", seconds / 60, seconds % 60);
        if (trusted)
            std::snprintf(line, sizeof line, "%5d %4u.%u %6s %10s %s\n", r.pid, used[best] / 10,
                          used[best] % 10, rss, time_text, r.name);
        else
            std::snprintf(line, sizeof line, "%5d %s\n", r.pid, r.name);
        append(line);
        records[best].pid = -1;
    }
    if (snapshot.self_only)
        append("top: the console shows this app only\n");
    if (!live)
    {
        finish();
        return;
    }
    append("\nCtrl+C (or L2+Circle) ends top.\n");
    monitor_previous_ = std::move(current);
    monitor_previous_count_ = count;
    monitor_last_ms_ = now_ms;
    monitor_next_ms_ = now_ms + 2000;
    state_ = State::monitoring;
}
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
    if (cmd == "top")
    {
        if (argc > 1)
        {
            usage("top");
            return true;
        }
        monitor_previous_.reset();
        monitor_previous_count_ = 0;
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        monitor_frame(static_cast<std::uint64_t>(now.tv_sec) * 1000 +
                      static_cast<std::uint64_t>(now.tv_nsec) / 1000000);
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
    if (cmd == "temps")
    {
        if (argc > 1)
        {
            usage("temps");
            return true;
        }
        const auto t = platform::temperatures();
        if (!t.cpu_known && !t.soc_known && !t.frequency_known)
        {
            diagnostic("temps: the PS5 did not report its temperatures to this app\n", 1);
            return true;
        }
        char line[64];
        if (t.cpu_known)
        {
            std::snprintf(line, sizeof line, "CPU        %d C\n", t.cpu);
            append(line);
        }
        if (t.soc_known)
        {
            std::snprintf(line, sizeof line, "SoC        %d C\n", t.soc);
            append(line);
        }
        if (t.frequency_known)
        {
            std::snprintf(line, sizeof line, "CPU clock  %ld MHz\n", t.frequency_mhz);
            append(line);
        }
        finish();
        return true;
    }
    if (cmd == "df")
    {
        // df [-h] [PATH...]: free space. Without a path: the places a PS5 keeps files,
        // each filesystem once.
        bool readable = false;
        int first = 1;
        if (first < argc && std::strcmp(argv[first], "-h") == 0)
        {
            readable = true;
            ++first;
        }
        if (first < argc && argv[first][0] == '-' && argv[first][1])
        {
            usage("df [-h] [PATH...]");
            return true;
        }
        static constexpr std::string_view usual =
            "/ /data /user /system_data /mnt/ext0 /mnt/ext1 /mnt/usb0 /mnt/usb1 /mnt/usb2 "
            "/mnt/usb3 /mnt/usb4 /mnt/usb5 /mnt/usb6 /mnt/usb7";
        char seen[16][88];
        unsigned seen_count = 0;
        int status = 0;
        append(readable ? "Filesystem   Size   Used  Avail  Use%  Mounted on\n"
                        : "Filesystem   1K-blocks        Used   Available  Use%  Mounted on\n");
        const auto show = [&](const char *where, bool named)
        {
            std::array<char, 1024> target{};
            platform::Filesystem fs;
            const int failure = path(where, target, false) ? platform::filesystem(target.data(), fs)
                                                           : errno;
            if (failure)
            {
                if (named)
                {
                    char message[1200];
                    std::snprintf(message, sizeof message, "df: %s: %s\n", where,
                                  std::strerror(failure));
                    report(message);
                    status = 1;
                }
                return;
            }
            if (!named)
            {
                for (unsigned i = 0; i < seen_count; ++i)
                    if (std::strcmp(seen[i], fs.mounted_on) == 0)
                        return;
                if (seen_count < 16)
                    std::memcpy(seen[seen_count++], fs.mounted_on, sizeof fs.mounted_on);
            }
            const auto total = fs.blocks * fs.block_size, free = fs.free_blocks * fs.block_size,
                       available = fs.available_blocks * fs.block_size;
            const auto used = total > free ? total - free : 0;
            const auto percent =
                used + available ? static_cast<unsigned>((used * 100 + used + available - 1) /
                                                         (used + available))
                                 : 0U;
            char line[256];
            if (readable)
            {
                char a[16], b[16], c[16];
                human(total, a, sizeof a);
                human(used, b, sizeof b);
                human(available, c, sizeof c);
                std::snprintf(line, sizeof line, "%-10.10s %6s %6s %6s  %3u%%  %s\n", fs.type, a, b,
                              c, percent, fs.mounted_on);
            }
            else
                std::snprintf(line, sizeof line, "%-10.10s %11llu %11llu %11llu  %3u%%  %s\n",
                              fs.type, static_cast<unsigned long long>(total / 1024),
                              static_cast<unsigned long long>(used / 1024),
                              static_cast<unsigned long long>(available / 1024), percent,
                              fs.mounted_on);
            append(line);
        };
        if (first < argc)
            for (int i = first; i < argc; ++i)
                show(argv[i], true);
        else
            for (std::size_t at = 0; at < usual.size();)
            {
                auto end = usual.find(' ', at);
                if (end == std::string_view::npos)
                    end = usual.size();
                char where[32];
                std::snprintf(where, sizeof where, "%.*s", static_cast<int>(end - at),
                              usual.data() + at);
                show(where, false);
                at = end + 1;
            }
        exit_status_ = status;
        finish();
        return true;
    }
    if (cmd == "games")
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
            size += static_cast<std::size_t>(std::snprintf(text + size, sizeof text - size, "%s%.15s",
                                                           i > 2 ? " " : "", argv[i]));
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
                              : result == Result::failed ? "cannot save in /data/ps5term/linux"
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
            std::snprintf(line, sizeof line, "Closed: %s PS5 %u, from the next time Linux starts.\n",
                          port.udp ? "udp" : "tcp", port.host);
        append(line);
        finish();
        return true;
    }
    return false;
}
} // namespace term
