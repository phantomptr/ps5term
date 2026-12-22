// PS5Term - saved commands checks. GPL-3.0-or-later
#include "saved_commands.hpp"
#include "small_file.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
using term::SavedCommands;
int main()
{
    char pattern[] = "/tmp/ps5term-commands-XXXXXX";
    const std::string root = mkdtemp(pattern);
    const std::string directory = root + "/ps5term", path = directory + "/commands";
    using Added = SavedCommands::Added;
    {
        SavedCommands commands(directory.c_str(), path.c_str());
        commands.load();
        assert(commands.count() == 0);
        assert(commands.add("  apt update\n") == Added::saved); // creates the directory
        assert(commands.add("apt update") == Added::duplicate);
        assert(commands.add("ls\t-la\x01 /data") == Added::saved);
        assert(commands.at(1) == "ls -la /data");
        assert(commands.add(" \n") == Added::unusable);
        assert(commands.add(std::string(241, 'x')) == Added::unusable);
        assert(commands.add(std::string(240, 'x')) == Added::saved);
        assert(commands.count() == 3 && commands.at(3).empty());
    }
    {
        SavedCommands commands(directory.c_str(), path.c_str());
        commands.load();
        assert(commands.count() == 3 && commands.at(0) == "apt update");
        assert(commands.remove(0) && !commands.remove(5));
        assert(commands.count() == 2 && commands.at(0) == "ls -la /data");
        for (int i = 0; commands.count() < SavedCommands::limit; ++i)
            assert(commands.add("echo " + std::to_string(i)) == Added::saved);
        assert(commands.add("one more") == Added::full);
    }
    {
        // A hand-edited file: blank and over-long lines are skipped, extra lines ignored.
        std::string text = "\n\nfirst\r\n" + std::string(300, 'y') + "\nsecond";
        assert(term::small_file::replace(directory.c_str(), path.c_str(), text));
        SavedCommands commands(directory.c_str(), path.c_str());
        commands.load();
        assert(commands.count() == 2 && commands.at(0) == "first" && commands.at(1) == "second");
        // A write that cannot happen leaves the list as it was.
        assert(chmod(directory.c_str(), 0500) == 0);
        if (geteuid() != 0)
        {
            assert(commands.add("third") == Added::failed && commands.count() == 2);
            assert(!commands.remove(0) && commands.at(0) == "first");
        }
        assert(chmod(directory.c_str(), 0700) == 0);
    }
    {
        char bytes[4];
        assert(term::small_file::read(path.c_str(), bytes, sizeof bytes) == -1); // larger
        assert(term::small_file::read((path + ".none").c_str(), bytes, sizeof bytes) == -1);
    }
    std::system(("rm -rf '" + root + "'").c_str());
    std::puts("PASS: saved commands add, clean, remove, reload, limits, failed writes");
}
