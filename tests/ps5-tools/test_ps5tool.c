/* PS5Term - tests for ps5tool's plain-C parts (ps5tool_logic.h): title ids, kinds, the rule
 * that only PS5 titles are started, names from param.json and param.sfo, launch results.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../tooling/ps5-tools/ps5tool_logic.h"

static void title_ids(void)
{
    assert(ps5tool_valid_title_id("PPSA01234"));
    assert(ps5tool_valid_title_id("CUSA00001"));
    assert(ps5tool_valid_title_id("NPXS40001"));
    assert(!ps5tool_valid_title_id(NULL));
    assert(!ps5tool_valid_title_id(""));
    assert(!ps5tool_valid_title_id("PPSA0123"));
    assert(!ps5tool_valid_title_id("PPSA012345"));
    assert(!ps5tool_valid_title_id("ppsa01234"));
    assert(!ps5tool_valid_title_id("PPS101234"));
    assert(!ps5tool_valid_title_id("PPSA0123A"));
    assert(!ps5tool_valid_title_id("PPSA 1234"));
    assert(!ps5tool_valid_title_id("../../etc"));
    assert(!ps5tool_valid_title_id("PPSA01234/"));
    assert(!ps5tool_valid_title_id("PPSA01234\n"));
}

static void kinds(void)
{
    assert(ps5tool_kind("PPSA01234", 1, 0) == PS5TOOL_PS5);
    assert(ps5tool_kind("PPSA01234", 1, 1) == PS5TOOL_PS4); /* anything PS4 about it */
    assert(ps5tool_kind("CUSA00001", 1, 0) == PS5TOOL_PS4);
    assert(ps5tool_kind("CUSA00001", 0, 1) == PS5TOOL_PS4);
    assert(ps5tool_kind("CUSA00001", 0, 0) == PS5TOOL_NOT_LISTED);
    /* The console's own apps: only with a param.json. Odd folder names: never. */
    assert(ps5tool_kind("NPXS40001", 1, 0) == PS5TOOL_OTHER);
    assert(ps5tool_kind("NPXS40001", 0, 1) == PS5TOOL_NOT_LISTED);
    assert(ps5tool_kind("addcont", 1, 0) == PS5TOOL_NOT_LISTED);
    assert(ps5tool_kind("PPSA\033[2J", 1, 0) == PS5TOOL_NOT_LISTED);
    assert(ps5tool_kind("addcont", 0, 1) == PS5TOOL_NOT_LISTED);
    assert(!strcmp(ps5tool_kind_name(PS5TOOL_PS5), "ps5"));
    assert(!strcmp(ps5tool_kind_name(PS5TOOL_PS4), "ps4"));
    assert(!strcmp(ps5tool_kind_name(PS5TOOL_OTHER), "other"));
}

/* The safety rule: nothing but a title with a param.json is started. */
static void launch_rule(void)
{
    assert(ps5tool_launch_refusal("PPSA01234", 1, 0) == NULL);
    /* Anything PS4 about a title refuses it, whatever else is there; so do the console's own apps.
     */
    assert(ps5tool_launch_refusal("PPSA01234", 1, 1) != NULL);
    assert(ps5tool_launch_refusal("CUSA00001", 1, 0) != NULL &&
           ps5tool_launch_refusal("CUSA00001", 1, 1) != NULL);
    assert(strstr(ps5tool_launch_refusal("NPXS40001", 1, 0), "own apps"));
    const char *ps4 = ps5tool_launch_refusal("CUSA00001", 0, 1);
    assert(ps4 && strstr(ps4, "PS4"));
    assert(ps5tool_launch_refusal("PPSA01234", 0, 0) != NULL);
    /* A bad id is refused whatever files are claimed for it. */
    static const char *const bad[] = {"",           "--force",      "ppsa01234", "PPSA0123",
                                      "PPSA012345", "../CUSA00001", "PPSA01234 "};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    {
        assert(ps5tool_launch_refusal(bad[i], 1, 0) != NULL);
        assert(ps5tool_launch_refusal(bad[i], 1, 1) != NULL);
    }
    assert(ps5tool_launch_refusal(NULL, 1, 0) != NULL);

    assert(!ps5tool_valid_user(0));
    assert(!ps5tool_valid_user(0xFFFFFFFFu));
    assert(ps5tool_valid_user(0x10000001u));
    assert(sizeof(struct ps5tool_launch_context) == 32);
    assert(offsetof(struct ps5tool_launch_context, user_id) == 4);
    assert(offsetof(struct ps5tool_launch_context, crash_report) == 16);
    assert(offsetof(struct ps5tool_launch_context, check_flag) == 24);
}

static void launch_results(void)
{
    assert(strstr(ps5tool_launch_sentence(0x80020002u), "kernel refused"));
    assert(strstr(ps5tool_launch_sentence(0x8002FFFFu), "kernel refused"));
    assert(strstr(ps5tool_launch_sentence(0x80940033u), "no homebrew title"));
    assert(ps5tool_launch_sentence(0x80940034u) == NULL);
    assert(ps5tool_launch_sentence(0x80030001u) == NULL);
    assert(ps5tool_launch_sentence(0xFFFFFFFFu) == NULL);
}

/* The name the scanner finds, from a copy with no byte after it that it may read (so the
 * sanitizers catch a read past the end). NULL when it finds none. */
static const char *name_of(const char *json, size_t size, size_t cap)
{
    static char name[256];
    char *copy = malloc(size ? size : 1);
    assert(copy && cap <= sizeof name);
    memcpy(copy, json, size);
    memset(name, '#', sizeof name);
    int found = ps5tool_title_name(copy, size, name, cap);
    free(copy);
    if (cap)
    {
        assert(strlen(name) < cap);
        assert(found == (name[0] != '\0'));
    }
    return found ? name : NULL;
}

static const char *name_in(const char *json)
{
    return name_of(json, strlen(json), 128);
}

static const char *name_cut(const char *json, size_t cap)
{
    return name_of(json, strlen(json), cap);
}

static const char game[] = "{\n"
                           "  \"ageLevel\": {\"US\": 13, \"default\": 12},\n"
                           "  \"applicationCategoryType\": 0,\n"
                           "  \"contentId\": \"UP0000-PPSA01234_00-0000000000000000\",\n"
                           "  \"titleName\": \"decoy at the top\",\n"
                           "  \"localizedParameters\": {\n"
                           "    \"ja-JP\": {\"titleName\": \"\\u30b2\\u30fc\\u30e0\"},\n"
                           "    \"defaultLanguage\": \"en-US\",\n"
                           "    \"fr-FR\": {\"titleName\": \"Le Jeu\"},\n"
                           "    \"en-US\": {\"notes\": [{\"titleName\": \"deeper decoy\"}], "
                           "\"titleName\" :\t\"The Game\"}\n"
                           "  },\n"
                           "  \"titleId\": \"PPSA01234\"\n"
                           "}\n";

static void names(void)
{
    /* The default language's name wins over other languages, deeper members and the top. */
    assert(!strcmp(name_in(game), "The Game"));
    /* A homebrew-style file: only a top-level name, after nested values to step over. */
    assert(!strcmp(name_in("{\"pubtools\":{\"titleName\":\"not this\",\"list\":[1,[2,{}],\"]}\"]},"
                           "\"titleId\":\"PSTM00001\",\"titleName\":\"PS5Term\"}"),
                   "PS5Term"));
    /* The default language is named but has no entry: the top-level name is used. */
    assert(!strcmp(name_in("{\"localizedParameters\":{\"defaultLanguage\":\"de-DE\","
                           "\"en-US\":{\"titleName\":\"English\"}},\"titleName\":\"Top\"}"),
                   "Top"));
    /* Escaped quotes and backslashes, \u characters (two halves for one past U+FFFF), and
     * control characters, which must not reach the terminal. */
    assert(!strcmp(name_in("{\"titleName\":\"Say \\\"Hi\\\" \\\\ \\/ \\u00e9\\u2122 "
                           "\\ud83c\\udfae\"}"),
                   "Say \"Hi\" \\ / \xC3\xA9\xE2\x84\xA2 \xF0\x9F\x8E\xAE"));
    assert(!strcmp(name_in("{\"titleName\":\"a\\u001b[2Jb\\nc\\ud800d\"}"), "a [2Jb c\xEF\xBF\xBD"
                                                                            "d"));
    assert(
        !strcmp(name_in("{\"titleName\":\"raw \xE3\x82\xB2 utf-8\"}"), "raw \xE3\x82\xB2 utf-8"));
    /* No name at all, a name that is not text, an empty one, and things that are not JSON. */
    assert(!name_in("{\"titleId\":\"PPSA01234\",\"localizedParameters\":{\"defaultLanguage\":"
                    "\"en-US\",\"en-US\":{}}}"));
    assert(!name_in("{\"titleName\":42}"));
    assert(!name_in("{\"titleName\":\"\"}"));
    assert(!name_in("{\"titleNameX\":\"no\",\"xtitleName\":\"no\"}"));
    assert(!name_in(""));
    assert(!name_in("   "));
    assert(!name_in("[\"titleName\",\"no\"]"));
    /* The second set of control codes (a terminal acts on U+009B as on ESC [) becomes a space too.
     */
    assert(!strcmp(name_in("{\"titleName\":\"a\\u009b2Jb\\u0080c\\u00a0d\"}"), "a 2Jb c\xC2\xA0"
                                                                               "d"));
    assert(!name_in("{\"titleName\":\"bad \\u12"));
    assert(!name_in("{\"titleName\":\"bad \\uZZZZ\"}"));
    /* Text cut off anywhere: never a crash, never a read past the end, and a name only once
     * the whole of it has arrived. */
    size_t full = strlen(game), name_end = (size_t)(strstr(game, "\"The Game\"") - game) + 10;
    for (size_t size = 0; size <= full; size++)
    {
        const char *name = name_of(game, size, 128);
        if (size >= name_end)
            assert(name && !strcmp(name, "The Game"));
        else
            assert(!name || !strcmp(name, "decoy at the top"));
    }
    /* A name longer than its buffer is cut between characters. */
    assert(!strcmp(name_cut("{\"titleName\":\"ab\\u30b2\\u30fc\"}", 6), "ab\xE3\x82\xB2"));
    assert(!strcmp(name_cut("{\"titleName\":\"ab\xE3\x82\xB2\xE3\x83\xBC\"}", 5), "ab"));
    assert(!strcmp(name_cut("{\"titleName\":\"abcdef\"}", 4), "abc"));
    assert(!name_cut("{\"titleName\":\"abcdef\"}", 1));
    assert(!name_cut("{\"titleName\":\"abcdef\"}", 0));
}

static void put16(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
}

static void put32(unsigned char *p, unsigned value)
{
    put16(p, value & 0xFFFF);
    put16(p + 2, value >> 16);
}

static void sfo_names(void)
{
    /* Two entries, CATEGORY and TITLE, as a PS4 package's param.sfo lays them out. */
    unsigned char sfo[20 + 32 + 16 + 24];
    char name[64];
    memset(sfo, 0, sizeof sfo);
    memcpy(sfo, "\0PSF\1\1\0\0", 8);
    put32(sfo + 8, 52);
    put32(sfo + 12, 68);
    put32(sfo + 16, 2);
    put16(sfo + 20, 0), put16(sfo + 22, 0x0204), put32(sfo + 24, 3), put32(sfo + 28, 4);
    put32(sfo + 32, 0);
    put16(sfo + 36, 9), put16(sfo + 38, 0x0204), put32(sfo + 40, 12), put32(sfo + 44, 20);
    put32(sfo + 48, 4);
    memcpy(sfo + 52, "CATEGORY\0TITLE", 15);
    memcpy(sfo + 68, "gd\0\0Old Game\x1b!", 14);
    assert(ps5tool_sfo_title(sfo, sizeof sfo, name, sizeof name) && !strcmp(name, "Old Game !"));
    /* Cut short anywhere, or pointing outside itself: no name and no read past the end. */
    for (size_t size = 0; size < sizeof sfo; size++)
    {
        unsigned char *copy = malloc(size ? size : 1);
        assert(copy);
        memcpy(copy, sfo, size);
        ps5tool_sfo_title(copy, size, name, sizeof name);
        assert(size >= 84 || !name[0]);
        free(copy);
    }
    put32(sfo + 48, 0xFFFFFFF0u);
    assert(!ps5tool_sfo_title(sfo, sizeof sfo, name, sizeof name));
    put32(sfo + 48, 4), put32(sfo + 40, 0xFFFFFFFFu);
    assert(!ps5tool_sfo_title(sfo, sizeof sfo, name, sizeof name));
    put32(sfo + 40, 12), put32(sfo + 16, 0xFFFFFFFFu);
    assert(!ps5tool_sfo_title(sfo, sizeof sfo, name, sizeof name));
    assert(!ps5tool_sfo_title((const unsigned char *)"not an sfo file, no....", 23, name, 64));
}

static size_t record(unsigned char *at, unsigned number, const char *name, unsigned length)
{
    size_t size = strlen(name);
    memset(at, 0, length);
    put32(at, number);
    put16(at + 4, length);
    at[6] = 4;
    at[7] = (unsigned char)size;
    memcpy(at + 8, name, size);
    return length;
}

static void folder_names(void)
{
    unsigned char block[256];
    char name[16];
    size_t used = 0, at = 0;
    used += record(block + used, 2, ".", 12);
    used += record(block + used, 2, "..", 12);
    used += record(block + used, 7, "PPSA01234", 20);
    used += record(block + used, 0, "CUSA00009", 20); /* a removed entry */
    used += record(block + used, 8, "a-name-too-long-to-keep", 32);
    used += record(block + used, 9, "CUSA00001", 24);
    assert(ps5tool_next_name(block, used, &at, name, sizeof name) && !strcmp(name, "PPSA01234"));
    assert(ps5tool_next_name(block, used, &at, name, sizeof name) && !strcmp(name, "CUSA00001"));
    assert(!ps5tool_next_name(block, used, &at, name, sizeof name) && at == used);
    /* Damaged blocks end the listing instead of running off the end. */
    for (size_t size = 0; size < used; size++)
    {
        unsigned char *copy = malloc(size ? size : 1);
        assert(copy);
        memcpy(copy, block, size);
        for (at = 0; ps5tool_next_name(copy, size, &at, name, sizeof name);)
            assert(at <= size);
        free(copy);
    }
    put16(block + 4, 0);
    at = 0;
    assert(!ps5tool_next_name(block, used, &at, name, sizeof name));
    put16(block + 4, 12), block[7] = 200;
    at = 0;
    assert(!ps5tool_next_name(block, used, &at, name, sizeof name));
}

int main(void)
{
    title_ids();
    kinds();
    launch_rule();
    launch_results();
    names();
    sfo_names();
    folder_names();
    puts("PASS: ps5tool title ids, kinds, PS5-only launch rule, title names, launch results");
    return 0;
}
