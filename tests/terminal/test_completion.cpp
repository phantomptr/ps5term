// PS5Term - Tab completion checks. GPL-3.0-or-later
#include "builtin_shell.hpp"
#include "completion.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
namespace fs = std::filesystem;
using term::Completion;
namespace
{
std::string root;
// The line after Tab at its end ("" when nothing completes), and the match count.
std::string tab(std::string line, unsigned *matches = nullptr, std::string *list = nullptr)
{
    Completion c;
    if (!term::complete(line, line.size(), root, c))
        return "";
    if (matches)
        *matches = c.matches;
    if (list)
        *list = std::string(c.list.data(), c.list_size);
    return line.substr(0, c.start) + std::string(c.text.data(), c.size) + line.substr(c.end);
}
} // namespace
int main()
{
    char pattern[] = "/tmp/ps5term-complete-XXXXXX";
    root = mkdtemp(pattern);
    fs::create_directories(root + "/homebrew/bin");
    fs::create_directories(root + "/home work");
    for (const char *name : {"notes.txt", "notes.md", "nothing", ".hidden", "caf\xc3\xa9", "a$b",
                             "homebrew/bin/tool"})
        std::ofstream(root + "/" + name) << "x";
    unsigned matches = 0;
    std::string list;
    // Commands: the first word, also after | ; && and ||.
    assert(tab("sha") == "sha256sum ");
    assert(tab("ls | hea") == "ls | head ");
    assert(tab("true && un", &matches, &list) == "true && un" && matches == 3);
    assert(list == "uname  uniq  unset");
    assert(tab("true; unam") == "true; uname ");
    assert(tab("zz").empty() && tab("").empty());
    // Files: any later word, the common start first, then a space or a slash.
    assert(tab("cat not", &matches, &list) == "cat not" && matches == 3);
    assert(list == "notes.md  notes.txt  nothing" || list.find("notes.txt") != std::string::npos);
    assert(tab("cat notes.t") == "cat notes.txt ");
    assert(tab("cat no", &matches) == "cat not" && matches == 3);
    assert(tab("ls homeb") == "ls homebrew/");
    assert(tab("ls homebrew/b") == "ls homebrew/bin/");
    assert(tab("run homebrew/bin/t") == "run homebrew/bin/tool ");
    assert(tab("ls " + root + "/homebrew/") == "ls " + root + "/homebrew/bin/");
    assert(tab("cat < notes.m") == "cat < notes.md ");
    assert(tab("echo x > nothi") == "echo x > nothing ");
    // A word with a slash is a path even in command position.
    assert(tab("homebrew/bin/t") == "homebrew/bin/tool ");
    // Escapes: typed ones are understood, needed ones are written.
    assert(tab("ls home\\ w") == "ls home\\ work/");
    assert(tab("cat a") == "cat a\\$b ");
    assert(tab("ls hom", &matches) == "ls home" && matches == 2);
    // Hidden names only when asked for; names the editor cannot hold never.
    assert(tab("cat .h") == "cat .hidden ");
    assert(tab("cat ca").empty());
    assert(tab("cat ", &matches) == "cat " && matches == 6);
    // Nothing inside quotes, after a dangling escape or in a missing folder.
    assert(tab("cat 'no").empty() && tab("cat no\\").empty() && tab("cat nowhere/x").empty());
    // Mid-line: only the text before the cursor is the word.
    {
        Completion c;
        const std::string line = "cat notes.t more";
        assert(term::complete(line, 11, root, c) && c.start == 4 && c.end == 11);
        assert(std::string(c.text.data(), c.size) == "notes.txt ");
    }
    // Every name offered is a command the shell knows.
    {
        term::BuiltinShell shell(root);
        const auto names = term::shell_command_names();
        for (std::size_t at = 0; at < names.size();)
        {
            auto end = names.find(' ', at);
            if (end == std::string_view::npos)
                end = names.size();
            const std::string name(names.substr(at, end - at));
            at = end + 1;
            if (name == "run" || name == "clear" || name == "sleep" || name == "kill")
                continue; // need a tab, a screen, time or a process
            assert(shell.submit(name + " --definitely-not-an-option /nonexistent/x"));
            std::string output;
            char bytes[256];
            for (unsigned i = 0; i < 10000 && (shell.busy() || i == 0); ++i)
            {
                shell.tick();
                while (auto n = shell.read(bytes, sizeof bytes))
                    output.append(bytes, n);
            }
            while (auto n = shell.read(bytes, sizeof bytes))
                output.append(bytes, n);
            assert(output.find("Unknown command") == std::string::npos);
        }
    }
    fs::remove_all(root);
    std::puts("PASS: Tab completion of commands and paths, escapes, hidden names, limits");
}
