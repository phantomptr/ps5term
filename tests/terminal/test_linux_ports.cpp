// PS5Term - ports opened into Linux: the list and its file. GPL-3.0-or-later
#include "linux_ports.hpp"
#include "small_file.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
using term::LinuxPort;
using term::LinuxPorts;
int main()
{
    LinuxPort port;
    assert(LinuxPorts::parse("8080", port) && port == (LinuxPort{8080, 8080, false}));
    assert(LinuxPorts::parse("tcp 2200 22", port) && port == (LinuxPort{2200, 22, false}));
    assert(LinuxPorts::parse(" udp\t5353  53 \r", port) && port == (LinuxPort{5353, 53, true}));
    for (const char *bad : {"", "80", "1023", "2222", "tcp 2222 22", "65536", "8080 0", "8080 x",
                            "8080 80 extra", "sctp 8080", "-1", "808080", "8080 65536"})
        assert(!LinuxPorts::parse(bad, port));
    char pattern[] = "/tmp/ps5term-ports-XXXXXX";
    const std::string root = mkdtemp(pattern), directory = root + "/linux",
                      path = directory + "/ports";
    using Result = LinuxPorts::Result;
    {
        LinuxPorts ports(directory.c_str(), path.c_str());
        ports.load();
        assert(ports.count() == 0);
        assert(ports.add({8080, 80, false}) == Result::done);
        assert(ports.add({8080, 8080, false}) == Result::duplicate);
        assert(ports.add({8080, 80, true}) == Result::done); // UDP is its own port
        assert(ports.add({80, 80, false}) == Result::invalid);
        assert(ports.add({2222, 22, false}) == Result::invalid);
        assert(ports.remove(9999, false) == Result::missing);
        for (unsigned i = 0; ports.count() < LinuxPorts::limit; ++i)
            assert(ports.add(LinuxPort{static_cast<std::uint16_t>(3000 + i), 3000, false}) ==
                   Result::done);
        assert(ports.add({4000, 4000, false}) == Result::full);
        assert(ports.remove(8080, false) == Result::done && ports.count() == LinuxPorts::limit - 1);
        assert(ports.at(0) == (LinuxPort{8080, 80, true}));
    }
    {
        LinuxPorts ports(directory.c_str(), path.c_str());
        ports.load();
        assert(ports.count() == LinuxPorts::limit - 1 &&
               ports.at(0) == (LinuxPort{8080, 80, true}));
        // A hand-edited file: bad lines and repeats are skipped.
        assert(term::small_file::replace(directory.c_str(), path.c_str(),
                                         "tcp 8080 80\nnonsense\ntcp 80 80\n8080\nudp 5353\n"));
        ports.load();
        assert(ports.count() == 2 && ports.at(1) == (LinuxPort{5353, 5353, true}));
        if (geteuid() != 0)
        {
            assert(chmod(directory.c_str(), 0500) == 0);
            assert(ports.add({9000, 9000, false}) == Result::failed && ports.count() == 2);
            assert(ports.remove(8080, false) == Result::failed && ports.count() == 2);
            assert(chmod(directory.c_str(), 0700) == 0);
        }
    }
    std::system(("rm -rf '" + root + "'").c_str());
    std::puts("PASS: Linux ports parse, add, remove, limits, reload, failed writes");
}
