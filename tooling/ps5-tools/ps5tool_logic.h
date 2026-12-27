/* PS5Term - ps5tool's plain-C parts: title ids, title kinds, names, launch results.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Nothing here touches the console, so tests/ps5-tools/test_ps5tool.c runs it on a host. */
#ifndef PS5TERM_PS5TOOL_LOGIC_H
#define PS5TERM_PS5TOOL_LOGIC_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* What sceSystemServiceLaunchApp reads. Not packed: crash_report sits at 16 and the whole
 * thing is 32 bytes; a packed copy would hand the console a different user. */
struct ps5tool_launch_context
{
    uint32_t structsize;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
};
_Static_assert(sizeof(struct ps5tool_launch_context) == 32, "the console expects 32 bytes");
_Static_assert(offsetof(struct ps5tool_launch_context, crash_report) == 16, "not packed");

enum ps5tool_kind
{
    PS5TOOL_NOT_LISTED,
    PS5TOOL_PS5,
    PS5TOOL_PS4,
    PS5TOOL_OTHER
};

/* Four capitals and five digits, nothing else: the id becomes part of a path and goes to the
 * console's launcher as it is. */
static int ps5tool_valid_title_id(const char *id)
{
    if (!id)
        return 0;
    for (int i = 0; i < 9; i++)
    {
        char c = id[i];
        if (i < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9'))
            return 0;
    }
    return id[9] == '\0';
}

/* The kind of the title in /user/appmeta/<id>, from which files it has. A PS5 title has
 * param.json and no param.sfo; a PS4 title has param.sfo (in /system_data/priv/appmeta/<id>). The console's own apps (NPXS...)
 * are listed as "other" when they have a param.json. A folder whose name is not a title id
 * is not listed at all: its name is not something to put on a terminal. */
static enum ps5tool_kind ps5tool_kind(const char *id, int has_param_json, int has_param_sfo)
{
    if (!ps5tool_valid_title_id(id))
        return PS5TOOL_NOT_LISTED;
    if (!strncmp(id, "NPXS", 4))
        return has_param_json ? PS5TOOL_OTHER : PS5TOOL_NOT_LISTED;
    if (has_param_sfo || !strncmp(id, "CUSA", 4))
        return has_param_sfo || has_param_json ? PS5TOOL_PS4 : PS5TOOL_NOT_LISTED;
    return has_param_json ? PS5TOOL_PS5 : PS5TOOL_NOT_LISTED;
}

static const char *ps5tool_kind_name(enum ps5tool_kind kind)
{
    return kind == PS5TOOL_PS5 ? "ps5" : kind == PS5TOOL_PS4 ? "ps4" : "other";
}

/* Why `launch` will not start this title, or NULL when it may. This is the safety rule: a PS4
 * package has powered a console off when launched on firmware 13.60, so only a title with a
 * param.json is ever handed to the console. There is no way around it on purpose. */
static const char *ps5tool_launch_refusal(const char *id, int has_param_json, int has_param_sfo)
{
    if (!ps5tool_valid_title_id(id))
        return "that is not a title id (four capital letters and five digits, like PPSA01234)";
    if (!strncmp(id, "NPXS", 4))
        return "it is one of the console's own apps, not a PS5 title";
    if (has_param_sfo || !strncmp(id, "CUSA", 4)) /* whatever else is there: anything PS4 about it refuses it */
        return "it is a PS4 title, and starting one has switched a console off";
    if (has_param_json)
        return NULL;
    return "no PS5 title with that id is installed";
}

/* The console answers 0 or 0xFFFFFFFF when nobody is signed in at the front. */
static int ps5tool_valid_user(uint32_t user)
{
    return user != 0 && user != 0xFFFFFFFFu;
}

/* A plain sentence for a failed launch, or NULL for a code with no known meaning. */
static const char *ps5tool_launch_sentence(uint32_t code)
{
    if (code == 0x80940033u)
        return "the console starts no homebrew title right now";
    if ((code & 0xFFFF0000u) == 0x80020000u)
        return "the console's kernel refused to start it";
    return NULL;
}

/* --- names ------------------------------------------------------------------------------ */

struct ps5tool_text
{
    char *out;
    size_t cap, used;
    int full;
};

/* Names end up on a terminal, so a control byte in one (an escape sequence, a newline) is
 * shown as a space. Once a byte does not fit, nothing later is added either. */
static void ps5tool_put(struct ps5tool_text *text, unsigned char byte)
{
    if (!text || !text->out)
        return;
    if (text->full || text->used + 1 >= text->cap)
    {
        text->full = 1;
        return;
    }
    text->out[text->used++] = byte < 0x20 || byte == 0x7F ? ' ' : (char)byte;
}

static void ps5tool_put_utf8(struct ps5tool_text *text, uint32_t c)
{
    if (c < 0x80)
    {
        ps5tool_put(text, (unsigned char)c);
        return;
    }
    if (c < 0xA0) /* the second set of control codes: a terminal acts on these too */
    {
        ps5tool_put(text, ' ');
        return;
    }
    if (c < 0x800)
    {
        ps5tool_put(text, (unsigned char)(0xC0 | c >> 6));
    }
    else if (c < 0x10000)
    {
        ps5tool_put(text, (unsigned char)(0xE0 | c >> 12));
        ps5tool_put(text, (unsigned char)(0x80 | (c >> 6 & 0x3F)));
    }
    else
    {
        ps5tool_put(text, (unsigned char)(0xF0 | c >> 18));
        ps5tool_put(text, (unsigned char)(0x80 | (c >> 12 & 0x3F)));
        ps5tool_put(text, (unsigned char)(0x80 | (c >> 6 & 0x3F)));
    }
    ps5tool_put(text, (unsigned char)(0x80 | (c & 0x3F)));
}

/* End the text; a name cut in the middle of a character loses that character, so the
 * terminal never sees half of one. */
static size_t ps5tool_finish(struct ps5tool_text *text)
{
    if (!text->out || !text->cap)
        return 0;
    size_t n = text->used, start = n;
    while (start > 0 && ((unsigned char)text->out[start - 1] & 0xC0) == 0x80)
        start--;
    if (start > 0 && (unsigned char)text->out[start - 1] >= 0xC0)
    {
        unsigned char lead = (unsigned char)text->out[start - 1];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        if (n - (start - 1) < need)
            n = start - 1;
    }
    while (n > 0 && text->out[n - 1] == ' ')
        n--;
    text->out[n] = '\0';
    text->used = n;
    return n;
}

static const char *ps5tool_json_space(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        p++;
    return p;
}

static int ps5tool_hex4(const char *p, const char *end, uint32_t *value)
{
    if (end - p < 4)
        return 0;
    *value = 0;
    for (int i = 0; i < 4; i++)
    {
        char c = p[i];
        uint32_t digit = c >= '0' && c <= '9'   ? (uint32_t)(c - '0')
                         : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10)
                         : c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10)
                                                : 16;
        if (digit > 15)
            return 0;
        *value = *value << 4 | digit;
    }
    return 1;
}

/* p is at a string's opening quote. Returns the place after its closing quote, or NULL when
 * the text ends first or an escape is broken. With `text`, the string's value goes there. */
static const char *ps5tool_json_string(const char *p, const char *end, struct ps5tool_text *text)
{
    if (p >= end || *p != '"')
        return NULL;
    for (p++; p < end; p++)
    {
        unsigned char c = (unsigned char)*p;
        if (c == '"')
            return p + 1;
        if (c != '\\')
        {
            ps5tool_put(text, c);
            continue;
        }
        if (++p >= end)
            return NULL;
        switch (*p)
        {
        case 'b':
        case 'f':
        case 'n':
        case 'r':
        case 't':
            ps5tool_put(text, ' ');
            break;
        case 'u':
        {
            uint32_t unit, low;
            if (!ps5tool_hex4(p + 1, end, &unit))
                return NULL;
            p += 4;
            /* Characters past U+FFFF come as two \u halves. */
            if (unit >= 0xD800 && unit < 0xDC00 && end - p > 6 && p[1] == '\\' && p[2] == 'u' &&
                ps5tool_hex4(p + 3, end, &low) && low >= 0xDC00 && low < 0xE000)
            {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                p += 6;
            }
            else if (unit >= 0xD800 && unit < 0xE000)
            {
                unit = 0xFFFD; /* half a pair on its own */
            }
            ps5tool_put_utf8(text, unit);
            break;
        }
        default: /* \" \\ \/ and anything else stand for the character itself */
            ps5tool_put(text, (unsigned char)*p);
        }
    }
    return NULL;
}

/* p is at the start of any value. Returns the place after it, or NULL when the text ends
 * inside it. */
static const char *ps5tool_json_skip(const char *p, const char *end)
{
    if (p >= end)
        return NULL;
    if (*p == '"')
        return ps5tool_json_string(p, end, NULL);
    if (*p != '{' && *p != '[')
    {
        while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' &&
               *p != '\n' && *p != '\r')
            p++;
        return p;
    }
    for (int depth = 0; p < end;)
    {
        if (*p == '"')
        {
            if (!(p = ps5tool_json_string(p, end, NULL)))
                return NULL;
            continue;
        }
        if (*p == '{' || *p == '[')
            depth++;
        else if ((*p == '}' || *p == ']') && --depth == 0)
            return p + 1;
        p++;
    }
    return NULL;
}

/* p is at an object's '{'. Returns the start of the value of its own member `key` (not one
 * deeper inside), or NULL. */
static const char *ps5tool_json_member(const char *p, const char *end, const char *key)
{
    if (!p || p >= end || *p != '{')
        return NULL;
    p++;
    for (;;)
    {
        char name[64];
        struct ps5tool_text text = {name, sizeof name, 0, 0};
        p = ps5tool_json_space(p, end);
        if (!(p = ps5tool_json_string(p, end, &text)))
            return NULL;
        name[text.used] = '\0';
        p = ps5tool_json_space(p, end);
        if (p >= end || *p != ':')
            return NULL;
        p = ps5tool_json_space(p + 1, end);
        if (!text.full && strcmp(name, key) == 0)
            return p < end ? p : NULL;
        if (!(p = ps5tool_json_skip(p, end)))
            return NULL;
        p = ps5tool_json_space(p, end);
        if (p >= end || *p != ',')
            return NULL;
        p++;
    }
}

static size_t ps5tool_json_text(const char *p, const char *end, char *out, size_t cap)
{
    struct ps5tool_text text = {out, cap, 0, 0};
    if (!p || !cap)
        return 0;
    out[0] = '\0';
    if (!ps5tool_json_string(p, end, &text))
    {
        out[0] = '\0';
        return 0;
    }
    return ps5tool_finish(&text);
}

/* The title's name from the text of a param.json: the titleName of the default language in
 * localizedParameters, or else a titleName at the top. Returns 1 with the name in `out`
 * (cut to fit), 0 when there is none; text that stops early is simply a file without one. */
static int ps5tool_title_name(const char *json, size_t size, char *out, size_t cap)
{
    const char *end = json + size, *root = ps5tool_json_space(json, end);
    char language[32];
    if (!cap)
        return 0;
    out[0] = '\0';
    const char *localized = ps5tool_json_member(root, end, "localizedParameters");
    if (ps5tool_json_text(ps5tool_json_member(localized, end, "defaultLanguage"), end, language,
                          sizeof language))
    {
        const char *chosen = ps5tool_json_member(localized, end, language);
        if (ps5tool_json_text(ps5tool_json_member(chosen, end, "titleName"), end, out, cap))
            return 1;
    }
    return ps5tool_json_text(ps5tool_json_member(root, end, "titleName"), end, out, cap) != 0;
}

static uint32_t ps5tool_le(const unsigned char *p, int bytes)
{
    uint32_t value = 0;
    for (int i = bytes - 1; i >= 0; i--)
        value = value << 8 | p[i];
    return value;
}

/* A PS4 title's name: the TITLE entry of its param.sfo. Returns 1 with the name, else 0. */
static int ps5tool_sfo_title(const unsigned char *sfo, size_t size, char *out, size_t cap)
{
    if (!cap)
        return 0;
    out[0] = '\0';
    if (size < 20 || memcmp(sfo, "\0PSF", 4) != 0)
        return 0;
    size_t keys = ps5tool_le(sfo + 8, 4), data = ps5tool_le(sfo + 12, 4);
    size_t count = ps5tool_le(sfo + 16, 4);
    if (keys > size || data > size || count > (size - 20) / 16)
        return 0;
    for (size_t i = 0; i < count; i++)
    {
        const unsigned char *entry = sfo + 20 + i * 16;
        size_t key = keys + ps5tool_le(entry, 2), length = ps5tool_le(entry + 4, 4);
        size_t at = ps5tool_le(entry + 12, 4);
        if (key > size || size - key < 6 || memcmp(sfo + key, "TITLE", 6) != 0)
            continue;
        if (at > size - data || length > size - data - at)
            return 0;
        struct ps5tool_text text = {out, cap, 0, 0};
        for (size_t k = 0; k < length && sfo[data + at + k]; k++)
            ps5tool_put(&text, sfo[data + at + k]);
        return ps5tool_finish(&text) != 0;
    }
    return 0;
}

/* --- folder listings -------------------------------------------------------------------- */

/* The next name in a block that getdirentries filled (the PS5's records: a 4-byte number,
 * 2-byte record length, a type byte, a name length byte, the name). `*at` moves along the
 * block. Returns 1 with a name, 0 when the block is used up or damaged. Unused records, "."
 * and "..", and names too long for `name` are passed over. */
static int ps5tool_next_name(const unsigned char *block, size_t used, size_t *at, char *name,
                             size_t cap)
{
    while (*at + 8 <= used)
    {
        const unsigned char *record = block + *at;
        size_t length = ps5tool_le(record + 4, 2), size = record[7];
        if (length < 8 || length > used - *at || 8 + size > length)
            break;
        *at += length;
        if (!ps5tool_le(record, 4) || size == 0 || size >= cap)
            continue;
        memcpy(name, record + 8, size);
        name[size] = '\0';
        if (strlen(name) != size || !strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        return 1;
    }
    *at = used;
    return 0;
}

#endif
