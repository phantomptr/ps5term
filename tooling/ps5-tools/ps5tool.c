/* PS5Term - ps5tool: list the console's installed titles and start one.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A PS5 program, started with PS5Term's `run` (through the ELF loader on port 9021):
 *     run /data/ps5term/bin/ps5tool.elf games
 *     run /data/ps5term/bin/ps5tool.elf launch PPSA01234
 *
 * A function the SDK's libraries declare but the console does not have makes the whole
 * program end at load with no message. So this file calls only what lxrun already calls on a
 * console (open, read, close, stat, getdirentries, printf, snprintf, strcmp, ...) and sorts
 * with its own loop; the two Sony libraries are asked for three functions and no more. */
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ps5tool_logic.h"

/* PS5TOOL_LIST_ONLY builds ps5titles.elf: `games` alone, without the libraries starting a
 * title needs, because one of them prints a line of its own as soon as it is loaded. */
#ifndef PS5TOOL_LIST_ONLY
/* The SDK ships these libraries without headers. */
int sceUserServiceInitialize(const void *options);
int sceUserServiceGetForegroundUser(uint32_t *user);
int sceSystemServiceLaunchApp(const char *title_id, const char **argv,
                              struct ps5tool_launch_context *context);
#endif

#define APPMETA "/user/appmeta"
/* An installed PS4 title keeps its param.sfo here; its folder in APPMETA has only the icon. */
#define APPMETA_PS4 "/system_data/priv/appmeta"
#define MAX_TITLES 2048

struct title
{
    char id[40];
    char name[128];
    enum ps5tool_kind kind;
};

static struct title titles[MAX_TITLES];
static unsigned char block[65536];
static unsigned char file_text[512 * 1024];

static int has_param_json(const char *id)
{
    char path[160];
    struct stat info;
    snprintf(path, sizeof path, APPMETA "/%s/param.json", id);
    return stat(path, &info) == 0;
}

static int has_param_sfo(const char *id)
{
    char path[160];
    struct stat info;
    snprintf(path, sizeof path, APPMETA_PS4 "/%s/param.sfo", id);
    if (stat(path, &info) == 0)
        return 1;
    snprintf(path, sizeof path, APPMETA "/%s/param.sfo", id);
    return stat(path, &info) == 0;
}

/* The start of a title's param file (all of it, for any real one). */
static size_t load(const char *folder, const char *id, const char *file)
{
    char path[160];
    size_t size = 0;
    snprintf(path, sizeof path, "%s/%s/%s", folder, id, file);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    while (size < sizeof file_text)
    {
        ssize_t got = read(fd, file_text + size, sizeof file_text - size);
        if (got <= 0)
            break;
        size += (size_t)got;
    }
    close(fd);
    return size;
}

static void read_name(const char *id, enum ps5tool_kind kind, char *name, size_t cap)
{
    name[0] = '\0';
    if (kind != PS5TOOL_PS4)
        ps5tool_title_name((const char *)file_text, load(APPMETA, id, "param.json"), name, cap);
    else if (!ps5tool_sfo_title(file_text, load(APPMETA_PS4, id, "param.sfo"), name, cap))
        ps5tool_sfo_title(file_text, load(APPMETA, id, "param.sfo"), name, cap);
}

static int games(void)
{
    int fd = open(APPMETA, O_RDONLY | O_DIRECTORY), count = 0, left_out = 0;
    if (fd < 0)
    {
        printf("ps5tool: cannot read " APPMETA ": %s\n", strerror(errno));
        return 1;
    }
    for (;;)
    {
        long base = 0;
        int got = getdirentries(fd, (char *)block, sizeof block, &base);
        size_t at = 0;
        char id[sizeof titles[0].id];
        if (got <= 0)
            break;
        while (ps5tool_next_name(block, (size_t)got, &at, id, sizeof id))
        {
            /* The name becomes part of a path only once it is known to be a title id. */
            int valid = ps5tool_valid_title_id(id);
            enum ps5tool_kind kind =
                ps5tool_kind(id, valid && has_param_json(id), valid && has_param_sfo(id));
            if (kind == PS5TOOL_NOT_LISTED)
                continue;
            if (count == MAX_TITLES)
            {
                left_out++;
                continue;
            }
            /* Kept in order as they arrive: the console's folder comes in no order. */
            int slot = count++;
            while (slot > 0 && strcmp(titles[slot - 1].id, id) > 0)
            {
                titles[slot] = titles[slot - 1];
                slot--;
            }
            strcpy(titles[slot].id, id);
            titles[slot].kind = kind;
        }
    }
    close(fd);
    for (int i = 0; i < count; i++)
    {
        read_name(titles[i].id, titles[i].kind, titles[i].name, sizeof titles[i].name);
        printf("%-9s  %-5s  %s\n", titles[i].id, ps5tool_kind_name(titles[i].kind),
               titles[i].name[0] ? titles[i].name : "(no name)");
    }
    if (!count)
        printf("No installed titles found in " APPMETA ".\n");
    if (left_out)
        printf("... and %d more that did not fit in the list.\n", left_out);
    return 0;
}

#ifndef PS5TOOL_LIST_ONLY
static int launch(const char *id)
{
    /* The check comes before anything is asked of the console; see ps5tool_launch_refusal.
     * A bad id never becomes part of a path either. */
    int valid = ps5tool_valid_title_id(id);
    const char *refusal = ps5tool_launch_refusal(id, valid && has_param_json(id), valid && has_param_sfo(id));
    if (refusal)
    {
        printf("ps5tool: not starting %s: %s.\n", valid ? id : "it", refusal);
        return 2;
    }
    char name[128];
    read_name(id, PS5TOOL_PS5, name, sizeof name);
    printf("Starting %s%s%s%s. The console switches to it, and may close PS5Term.\n", id,
           name[0] ? " (" : "", name, name[0] ? ")" : "");
    fflush(stdout); /* the console may end this program before it returns from the launch */

    uint32_t user = 0;
    struct ps5tool_launch_context context;
    const char *arguments[] = {NULL};
    sceUserServiceInitialize(NULL); /* fails harmlessly when it is already set up */
    int have_user = sceUserServiceGetForegroundUser(&user) >= 0 && ps5tool_valid_user(user);
    if (!have_user)
    {
        printf("ps5tool: %s was not started: nobody is signed in on the console.\n", id);
        return 1;
    }
    memset(&context, 0, sizeof context);
    context.structsize = sizeof context;
    context.user_id = user;
    int result = sceSystemServiceLaunchApp(id, arguments, &context);
    if (result >= 0)
    {
        printf("Started %s (app id 0x%x).\n", id, (unsigned)result);
        return 0;
    }
    const char *why = ps5tool_launch_sentence((uint32_t)result);
    printf("ps5tool: %s did not start: 0x%08x%s%s.\n", id, (unsigned)result, why ? ", " : "",
           why ? why : "");
    return 1;
}
#endif

int main(int argc, char **argv)
{
    int status = 2;
    if (argc == 2 && !strcmp(argv[1], "games"))
        status = games();
#ifndef PS5TOOL_LIST_ONLY
    else if (argc == 3 && !strcmp(argv[1], "launch"))
        status = launch(argv[2]);
#endif
    else
        printf("usage: ps5tool games            list installed titles: id, kind, name\n"
               "       ps5tool launch TITLEID   start a PS5 title (PS4 titles are refused)\n");
    fflush(stdout);
    return status;
}
