// PS5Term - console facts: title names, title ids, free space. GPL-3.0-or-later
#include "platform/console_info.hpp"
#include <cassert>
#include <cstdio>
#include <string>
using namespace term::platform;
int main()
{
    assert(title_id("PPSA01234") && title_id("CUSA12345") && title_id("FAKE99260"));
    assert(!title_id("PPSA0123") && !title_id("ppsa01234") && !title_id("PPSA0123X") &&
           !title_id("PPSA012345"));
    char name[64];
    const std::string json = R"({"contentId":"x","localizedParameters":{"defaultLanguage":"en-US",
      "en-US":{"titleName" : "A \"Quoted\" Game\u0021 \u00e9"},"ja-JP":{"titleName":"other"}}})";
    assert(title_name(json, name, sizeof name) == 18);
    assert(std::string(name) == "A \"Quoted\" Game! ?");
    assert(title_name("{\"titleName\":\"Caf\xc3\xa9\"}", name, sizeof name) == 5);
    assert(title_name("{\"title\":\"x\"}", name, sizeof name) == 0);
    assert(title_name("{\"titleName\":12}", name, sizeof name) == 0);
    assert(title_name("{\"titleName\":\"abcdefgh\"}", name, 5) == 4 && std::string(name) == "abcd");
    assert(title_name("{\"titleName\":\"bad \\u12", name, sizeof name) == 4); // cut escape
    Filesystem fs;
    assert(filesystem("/", fs) == 0 && fs.block_size && fs.blocks >= fs.free_blocks);
    assert(filesystem("/definitely/not/here", fs) != 0);
    assert(!notify("host builds have no PS5 to notify"));
    const auto t = temperatures();
    assert(!t.cpu_known && !t.soc_known && !t.frequency_known);
    std::puts("PASS: title names and ids, free space, host fallbacks");
}
