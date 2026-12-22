// PS5Term - `ps5` from inside Linux: the app's side. GPL-3.0-or-later
#include "linux_bridge.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
namespace fs = std::filesystem;
using term::LinuxBridge;
namespace
{
std::string slurp(const fs::path &path)
{
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
}
struct Reply
{
    std::string out;
    int status = -1;
};
// What the guest's `ps5` does: write the request whole, wait for the status, read both.
Reply ask(LinuxBridge &bridge, const fs::path &directory, const std::string &id,
          const std::string &request, std::uint64_t &now)
{
    {
        std::ofstream file(directory / (id + ".tmp"));
        file << request;
    }
    fs::rename(directory / (id + ".tmp"), directory / (id + ".req"));
    for (unsigned i = 0; i < 200 && !fs::exists(directory / (id + ".status")); ++i)
        bridge.tick(now += 100000);
    Reply reply;
    if (!fs::exists(directory / (id + ".status")))
        return reply;
    reply.out = slurp(directory / (id + ".out"));
    reply.status = std::stoi(slurp(directory / (id + ".status")));
    assert(!fs::exists(directory / (id + ".req")));
    fs::remove(directory / (id + ".out"));
    fs::remove(directory / (id + ".status"));
    return reply;
}
} // namespace
int main(int argc, char **argv)
{
    if (argc == 4 && std::string(argv[1]) == "serve")
    {
        // test_linux_bridge serve DIRECTORY SECONDS: answer real requests, for the guest
        // script's own test (tests/guest/test-ps5-bridge.sh).
        LinuxBridge bridge(argv[2]);
        std::uint64_t now = 0;
        for (int i = 0; i < std::atoi(argv[3]) * 100; ++i)
        {
            bridge.tick(now += 10000);
            usleep(10000);
        }
        bridge.stop();
        return 0;
    }
    char line[256];
    assert(LinuxBridge::command_line("free\n-h", line, sizeof line));
    assert(std::string(line) == "'free' '-h'");
    assert(LinuxBridge::command_line("notify\nit's; rm -rf $HOME | x", line, sizeof line));
    assert(std::string(line) == "'notify' 'it'\\''s; rm -rf $HOME | x'");
    assert(!LinuxBridge::command_line("rm\n-rf\n/data", line, sizeof line));
    assert(!LinuxBridge::command_line("", line, sizeof line));
    assert(!LinuxBridge::command_line("free;ls", line, sizeof line));
    assert(!LinuxBridge::command_line("notify\na\tb", line, sizeof line)); // control bytes
    assert(!LinuxBridge::command_line("free\n-h", line, 8));
    assert(LinuxBridge::permitted("games") && !LinuxBridge::permitted("game") &&
           !LinuxBridge::permitted("df") && !LinuxBridge::permitted("temps") &&
           !LinuxBridge::permitted("cat") && !LinuxBridge::permitted(""));

    char pattern[] = "/tmp/ps5term-bridge-XXXXXX";
    const fs::path root = mkdtemp(pattern), directory = root / "bridge";
    const std::string path = directory.string();
    LinuxBridge bridge(path.c_str());
    std::uint64_t now = 1000000;
    bridge.tick(now); // creates the folder
    assert(fs::is_directory(directory));
    auto reply = ask(bridge, directory, "101.1", "sysinfo\n", now);
    assert(reply.status == 0 && reply.out.find("Model:") != std::string::npos);
    reply = ask(bridge, directory, "102.1", "notify\nhello from Linux\n", now);
    assert(reply.status == 1 && reply.out.find("did not accept") != std::string::npos);
    reply = ask(bridge, directory, "103.1", "rm\n-rf\n/data\n", now);
    assert(reply.status == 2 && reply.out.find("commands are:") != std::string::npos);
    reply = ask(bridge, directory, "104.1", "sysinfo\n--nonsense\n", now);
    assert(reply.status == 2 && reply.out.find("usage: sysinfo") != std::string::npos);
    reply = ask(bridge, directory, "104.2", "df\n-h\n", now); // no longer offered
    assert(reply.status == 2 && reply.out.find("commands are:") != std::string::npos);
    reply = ask(bridge, directory, "105.1", std::string(5000, 'x'), now); // too large
    assert(reply.status == 2);
    // The guest's quoting cannot reach the shell: this is one argument to notify.
    reply = ask(bridge, directory, "106.1", "notify\nx' ; sysinfo ; echo '\n", now);
    assert(reply.status == 1 && reply.out.find("Model:") == std::string::npos);
    // Names that are not requests are left alone and never answered.
    std::ofstream(directory / ".hidden.req") << "sysinfo\n";
    std::ofstream(directory / "bad name.req") << "sysinfo\n";
    std::ofstream(directory / "notes.txt") << "keep";
    for (unsigned i = 0; i < 20; ++i)
        bridge.tick(now += 300000);
    assert(fs::exists(directory / ".hidden.req") && fs::exists(directory / "bad name.req"));
    assert(!fs::exists(directory / ".hidden.status"));
    // Several waiting: each is answered.
    for (const char *id : {"201.1", "202.1", "203.1"})
    {
        std::ofstream(directory / (std::string(id) + ".tmp")) << "sysinfo\n";
        fs::rename(directory / (std::string(id) + ".tmp"), directory / (std::string(id) + ".req"));
    }
    for (unsigned i = 0; i < 60; ++i)
        bridge.tick(now += 300000);
    for (const char *id : {"201.1", "202.1", "203.1"})
        assert(slurp(directory / (std::string(id) + ".status")) == "0\n");
    // Linux stopped: answers and requests nobody will read are removed; other files stay.
    std::ofstream(directory / "301.1.req") << "sysinfo\n";
    bridge.stop();
    assert(!fs::exists(directory / "201.1.out") && !fs::exists(directory / "203.1.status") &&
           !fs::exists(directory / "301.1.req"));
    assert(fs::exists(directory / "notes.txt") && fs::exists(directory / "bad name.req"));
    fs::remove_all(root);
    std::puts("PASS: Linux bridge quoting, allowed commands, answers, cleanup");
}
