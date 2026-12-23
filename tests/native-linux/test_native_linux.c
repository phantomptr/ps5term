/* PS5Term - tests for the parts of lxrun that are plain C: instruction lengths (x86len.h)
 * and SHA-256, gzip and tar (unpack.h).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../tooling/native-linux/linedisc.h"
#include "../../tooling/native-linux/procfs.h"
#include "../../tooling/native-linux/unpack.h"
#include "../../tooling/native-linux/x86len.h"
#include "unpack_fixture.inc"

static unsigned decode_hex(const char *hex, unsigned *flags, unsigned *rip)
{
    unsigned char bytes[32];
    size_t n = 0;
    for (; hex[0] && hex[1]; hex += 2)
    {
        unsigned value;
        if (hex[0] == ' ')
        {
            hex--;
            continue;
        }
        sscanf(hex, "%2x", &value);
        bytes[n++] = (unsigned char)value;
    }
    struct x86_insn in = x86_decode(bytes, n);
    if (flags)
        *flags = in.flags;
    if (rip)
        *rip = in.rip_disp;
    return in.length;
}
static void lengths(void)
{
    /* each: the bytes of one instruction followed by a byte of the next (0x90), and its length */
    static const struct
    {
        const char *hex;
        unsigned length, flags;
    } cases[] = {
        {"b827000000 90", 5, 0},            /* mov $39,%eax */
        {"0f05 90", 2, X86_SYSCALL},        /* syscall */
        {"480f05 90", 3, 0},                /* a prefixed form is not the plain system call */
        {"4889e8 90", 3, 0},                /* mov %rbp,%rax */
        {"4c8b4c2420 90", 5, 0},            /* mov 0x20(%rsp),%r9 */
        {"48c7c0fcffffff 90", 7, 0},        /* mov $-4,%rax */
        {"48b8efcdab8967452301 90", 10, 0}, /* movabs $...,%rax */
        {"66b83412 90", 4, 0},              /* mov $0x1234,%ax */
        {"c3 90", 1, X86_BRANCH | X86_RET}, /* ret */
        {"eb10 90", 2, X86_BRANCH},         /* jmp short */
        {"7553 90", 2, X86_BRANCH},         /* jne short */
        {"0f88e3000000 90", 6, X86_BRANCH}, /* js near */
        {"e868260000 90", 5, X86_BRANCH},   /* call */
        {"ff15ea0f0500 90", 6, X86_BRANCH}, /* call *0x50fea(%rip): holds the bytes 0f 05 */
        {"ffd0 90", 2, X86_BRANCH},         /* call *%rax */
        {"ff30 90", 2, 0},                  /* push (%rax) */
        {"488d3d720f0500 90", 7, 0},        /* lea 0x50f72(%rip),%rdi: holds the bytes 0f 05 */
        {"64488b042500000000 90", 9, 0},    /* mov %fs:0,%rax */
        {"0fb65340 90", 4, 0},              /* movzbl 0x40(%rbx),%edx */
        {"f30f6f0424 90", 5, 0},            /* movdqu (%rsp),%xmm0 */
        {"660f3a0fc108 90", 6, 0},          /* palignr $8,%xmm1,%xmm0 */
        {"660f3800c1 90", 5, 0},            /* pshufb %xmm1,%xmm0 */
        {"c5f877 90", 3, 0},                /* vzeroupper */
        {"c5fc1000 90", 4, 0},              /* vmovups (%rax),%ymm0 */
        {"c4e37d0fc108 90", 6, 0},          /* vpalignr $8,%ymm1,%ymm0,%ymm0 */
        {"62f17c481000 90", 6, 0},          /* vmovups (%rax),%zmm0 */
        {"8f4878c3c838 90", 6, 0},          /* vprotq $0x38,%xmm8,%xmm9 (XOP) */
        {"8f00 90", 2, 0},                  /* pop (%rax): not XOP */
        {"f7c001000000 90", 6, 0},          /* test $1,%eax */
        {"f7d8 90", 2, 0},                  /* neg %eax */
        {"f605000000007f 90", 7, 0},        /* testb $0x7f,0(%rip) */
        {"c8100000 90", 4, 0},              /* enter */
        {"6690 90", 2, 0},                  /* a two-byte nop */
        {"662e0f1f840000000000 90", 10, 0}, /* a ten-byte nop */
        {"f0480fb10f 90", 5, 0},            /* lock cmpxchg %rcx,(%rdi) */
        {"0f0b 90", 2, 0},                  /* ud2 */
        {"cc 90", 1, 0},                    /* int3 */
        {"06 90", 1, X86_BAD},              /* not an instruction in 64-bit code */
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++)
    {
        unsigned flags, length = decode_hex(cases[i].hex, &flags, NULL);
        if (length != cases[i].length || flags != cases[i].flags)
        {
            fprintf(stderr, "x86len: %s gave length %u flags %u, expected %u and %u\n",
                    cases[i].hex, length, flags, cases[i].length, cases[i].flags);
            exit(1);
        }
    }
    unsigned rip = 0;
    assert(decode_hex("488d3d720f0500", NULL, &rip) == 7 &&
           rip == 3); /* where the rip-relative displacement sits */
    assert(decode_hex("f605000000007f", NULL, &rip) == 7 && rip == 2);
    assert(decode_hex("4889e8", NULL, &rip) == 3 && rip == 0);
    /* cut short: reported as not understood, never read past the end */
    unsigned char cut[2] = {0xb8, 0x27};
    struct x86_insn in = x86_decode(cut, 2);
    assert(in.length == 1 && (in.flags & X86_BAD));
}

static unsigned files, folders, links, hard_links, long_names;
static int each(const struct tar_entry *entry, void *context)
{
    (void)context;
    if (entry->type == '5')
        folders++;
    if (entry->type == '2')
    {
        links++;
        assert(!strcmp(entry->path, "./bin/sh") && !strcmp(entry->link, "/bin/tool"));
    }
    if (entry->type == '1')
    {
        hard_links++;
        assert(!strcmp(entry->link, "bin/tool"));
    }
    if (entry->type == '0')
    {
        files++;
        if (!strcmp(entry->path, "./bin/tool"))
            assert(entry->size == 20 && entry->mode == 0755 &&
                   !memcmp(entry->data, "#!/bin/sh\necho tool\n", 20));
        if (strlen(entry->path) > 100)
        {
            long_names++;
            assert(entry->size == 10 && !memcmp(entry->data, "long name\n", 10));
        }
        if (!strcmp(entry->path, "./text"))
            assert(entry->size == 45 * 40 &&
                   !memcmp(entry->data + 45 * 39, "The quick brown fox", 19));
    }
    return 0;
}
static int stop_at_first(const struct tar_entry *entry, void *context)
{
    (void)entry;
    (void)context;
    return 7;
}
static void unpack(void)
{
    char hex[65];
    struct sha256 sum;
    sha256_start(&sum);
    sha256_add(&sum, (const uint8_t *)"abc", 3);
    sha256_end(&sum, hex);
    assert(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    sha256_start(&sum);
    sha256_end(&sum, hex);
    assert(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha256_start(&sum); /* fed in uneven pieces across block ends */
    for (size_t at = 0, step = 1; at < sizeof fixture_gz; step = step * 3 % 71 + 1)
    {
        size_t take = sizeof fixture_gz - at < step ? sizeof fixture_gz - at : step;
        sha256_add(&sum, fixture_gz + at, take);
        at += take;
    }
    sha256_end(&sum, hex);
    assert(!strcmp(hex, FIXTURE_GZ_SHA256));

    size_t at, size;
    assert(gzip_layout(fixture_gz, sizeof fixture_gz, &at, &size) == 0 && size == FIXTURE_TAR_SIZE);
    uint8_t *tar = malloc(size);
    assert(inflate_all(fixture_gz + at, sizeof fixture_gz - at - 8, tar, size) == (long)size);
    assert(tar_walk(tar, size, each, NULL) == 0);
    assert(folders == 2 && files == 3 && links == 1 && hard_links == 1 && long_names == 1);
    assert(tar_walk(tar, size, stop_at_first, NULL) == 7);
    assert(tar_walk(tar, 700, stop_at_first, NULL) == 7 &&
           tar_walk(tar + 512, 700, stop_at_first, NULL) == 7);
    {
        unsigned before = files + folders + links + hard_links;
        assert(tar_walk(tar, 700, each, NULL) == -1 &&
               files + folders + links + hard_links == before + 1);
    } /* cut off: refused after its one whole entry */
    /* too small a place to unpack into, and damaged data, are refused */
    assert(inflate_all(fixture_gz + at, sizeof fixture_gz - at - 8, tar, size - 1) == -1);
    assert(inflate_all(fixture_gz + at, 40, tar, size) == -1);
    unsigned char damaged[sizeof fixture_gz];
    memcpy(damaged, fixture_gz, sizeof damaged);
    for (size_t i = at; i < at + 6; i++)
        damaged[i] = 0xff;
    assert(inflate_all(damaged + at, sizeof damaged - at - 8, tar, size) == -1);
    free(tar);
    /* a stored (uncompressed) block */
    uint8_t text[32];
    assert(gzip_layout(fixture_stored_gz, sizeof fixture_stored_gz, &at, &size) == 0 && size == 12);
    assert(inflate_all(fixture_stored_gz + at, sizeof fixture_stored_gz - at - 8, text, size) ==
               12 &&
           !memcmp(text, "stored block", 12));
    assert(gzip_layout((const uint8_t *)"not gzip at all, no", 19, &at, &size) == -1);
}

/* The line discipline: what was typed, what the reader gets, what is echoed, which signals. */
static struct typed
{
    uint8_t read[4096], echo[4096];
    size_t nread, necho;
    int signals[8], nsignals, echo_at_signal;
} seen;
static void to_reader(void *context, const uint8_t *bytes, size_t size)
{
    (void)context;
    memcpy(seen.read + seen.nread, bytes, size);
    seen.nread += size;
}
static void to_echo(void *context, const uint8_t *bytes, size_t size)
{
    (void)context;
    memcpy(seen.echo + seen.necho, bytes, size);
    seen.necho += size;
}
static void to_signal(void *context, int number)
{
    (void)context;
    seen.echo_at_signal = (int)seen.necho;
    seen.signals[seen.nsignals++] = number;
}
static uint8_t line_typed[64];
static uint16_t line_held;
static void type(uint32_t lflag, uint32_t iflag, const char *keys, size_t size)
{
    static const uint8_t cc[19] = {3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22};
    struct linedisc line = {iflag,      LD_OPOST | LD_ONLCR, lflag, cc,        line_typed,
                            &line_held, sizeof line_typed,   NULL,  to_reader, to_echo,
                            to_signal};
    memset(&seen, 0, sizeof seen);
    linedisc_input(&line, (const uint8_t *)keys, size);
}
#define TYPE(lflag, iflag, keys) type(lflag, iflag, keys, sizeof keys - 1)
#define READ_IS(text) (seen.nread == sizeof text - 1 && !memcmp(seen.read, text, sizeof text - 1))
#define ECHO_IS(text) (seen.necho == sizeof text - 1 && !memcmp(seen.echo, text, sizeof text - 1))
static void terminal_lines(void)
{
    const uint32_t cooked = LD_ISIG | LD_ICANON | LD_ECHO | LD_ECHOE | LD_ECHOCTL | LD_IEXTEN;
    line_held = 0;
    TYPE(cooked, LD_ICRNL,
         "abc\177d\r"); /* a line, with one character taken back; Enter is a carriage return */
    assert(READ_IS("abd\n") && ECHO_IS("abc\b \bd\r\n") && line_held == 0);
    TYPE(cooked, LD_ICRNL, "half"); /* nothing is read until the line ends */
    assert(seen.nread == 0 && ECHO_IS("half") && line_held == 4);
    TYPE(cooked, LD_ICRNL, " more\n");
    assert(READ_IS("half more\n"));
    TYPE(cooked, 0, "one two  \027x\n"); /* Ctrl+W takes back a word and the blanks after it */
    assert(READ_IS("one x\n"));
    TYPE(cooked, 0, "gone\025kept\n"); /* Ctrl+U takes back the line */
    assert(READ_IS("kept\n"));
    TYPE(cooked, 0, "a\303\251\177\n"); /* a two-byte character goes as one */
    assert(READ_IS("a\n"));
    TYPE(cooked, 0, "\001\n"); /* a control character is shown as ^A, and read as itself */
    assert(READ_IS("\001\n") && ECHO_IS("^A\r\n"));
    TYPE(cooked, 0,
         "typed\003"); /* Ctrl+C: a signal, sent before its echo; what was typed is dropped */
    assert(seen.nsignals == 1 && seen.signals[0] == 2 && seen.nread == 0 && line_held == 0 &&
           seen.echo_at_signal == 5 && seen.necho == 7);
    TYPE(cooked, 0, "\034\032");
    assert(seen.nsignals == 2 && seen.signals[0] == 3 && seen.signals[1] == 20);
    TYPE(cooked, 0,
         "\004"); /* Ctrl+D with nothing typed: the mark the reading side turns into "end" */
    assert(READ_IS("\004") && seen.necho == 0);
    TYPE(cooked, 0, "part\004"); /* ...with something typed: that, without a line end */
    assert(READ_IS("part") && line_held == 0);
    TYPE(cooked & ~LD_ISIG, 0, "\003\n"); /* signals off: Ctrl+C is a character */
    assert(READ_IS("\003\n") && seen.nsignals == 0);
    TYPE(cooked & ~LD_ECHO, 0, "secret\n"); /* a password prompt */
    assert(READ_IS("secret\n") && seen.necho == 0);
    TYPE((cooked & ~LD_ECHO) | LD_ECHONL, 0, "secret\n");
    assert(ECHO_IS("\r\n"));
    /* single keys (what a shell's own line editor asks for): as they come, nothing collected */
    TYPE(LD_ISIG, LD_ICRNL, "x\r\177\004");
    assert(READ_IS("x\n\177\004") && seen.necho == 0 && line_held == 0);
    TYPE(0, 0, "\003\r");
    assert(READ_IS("\003\r") && seen.nsignals == 0);
    TYPE(0, LD_IGNCR, "a\rb");
    assert(READ_IS("ab"));
    TYPE(0, LD_INLCR | LD_ISTRIP, "\n\341");
    assert(READ_IS("\ra"));
    /* a line longer than there is room for: cut, but it still ends, and nothing is written past the
     * room */
    char longer[200];
    memset(longer, 'z', sizeof longer);
    longer[sizeof longer - 1] = '\n';
    type(cooked, 0, longer, sizeof longer);
    assert(seen.nread == sizeof line_typed && seen.read[seen.nread - 1] == '\n' &&
           seen.read[0] == 'z' && line_held == 0);
    /* more single keys at once than the batch holds */
    static char many[3000];
    memset(many, 'k', sizeof many);
    type(0, 0, many, sizeof many);
    assert(seen.nread == sizeof many);
}

/* /proc: what paths name, and the text ps and top read. */
static void proc_files(void)
{
    int pid, number;
#define NODE(path) proc_parse(path, 42, &pid, &number)
    assert(NODE("/proc") == PROC_ROOT && NODE("/proc/") == PROC_ROOT &&
           NODE("/process") == PROC_NONE);
    assert(NODE("/proc/self") == PROC_PROCESS && pid == 42);
    assert(NODE("/proc/self/stat") == PROC_STAT && pid == 42 && NODE("/proc/stat") == PROC_SYSTEM);
    assert(NODE("/proc/selfish") == PROC_NONE && NODE("/proc/7x") == PROC_NONE);
    assert(NODE("/proc/1234/cmdline") == PROC_CMDLINE && pid == 1234);
    assert(NODE("/proc/self/fd") == PROC_FDS && NODE("/proc/self/fd/17") == PROC_FD &&
           number == 17);
    assert(NODE("/proc/self/fd/x") == PROC_NONE && NODE("/proc/self/fd/1/2") == PROC_NONE);
    assert(NODE("/proc/0/stat") == PROC_NONE && NODE("/proc/99999999999/stat") == PROC_NONE);
    assert(NODE("/proc/sys/kernel/osrelease") == PROC_OSRELEASE &&
           NODE("/proc/nothing") == PROC_NONE);
#undef NODE
    struct proc_facts facts = {.pid = 7,
                               .parent = 1,
                               .group = 7,
                               .session = 7,
                               .foreground = 7,
                               .threads = 2,
                               .state = 'S',
                               .name = "a b) c",
                               .command = "sh\0-c\0ls",
                               .command_size = 9,
                               .started = 500,
                               .used = 25,
                               .resident = 8192};
    struct proc_system system = {
        .uptime = 12345, .used = 25, .total = 8ull << 30, .available = 4ull << 30, .now = 1000};
    char text[2048];
    size_t size = proc_text(PROC_STAT, &facts, &system, text, sizeof text);
    /* fields are counted from the last ")", as ps does; there are 52 in all */
    char *rest = strrchr(text, ')');
    int fields = 2, parent = 0;
    assert(size && rest && sscanf(rest + 2, "S %d", &parent) == 1 && parent == 1);
    for (char *word = strtok(rest + 1, " \n"); word; word = strtok(NULL, " \n"))
    {
        fields++;
        if (fields == 14)
            assert(!strcmp(word, "25"));
        if (fields == 20)
            assert(!strcmp(word, "2"));
        if (fields == 22)
            assert(!strcmp(word, "500"));
        if (fields == 24)
            assert(!strcmp(word, "2"));
    }
    assert(fields == 52);
    assert(proc_text(PROC_CMDLINE, &facts, &system, text, sizeof text) == 9 &&
           !memcmp(text, "sh\0-c\0ls", 9));
    assert(proc_text(PROC_STAT, NULL, &system, text, sizeof text) == 0);
    size = proc_text(PROC_UPTIME, NULL, &system, text, sizeof text);
    assert(size == strlen(text) && !strcmp(text, "123.45 0.00\n"));
    assert(proc_text(PROC_MEMINFO, NULL, &system, text, 20) == 19); /* cut, and ended */
    /* folder entries: whole or not at all */
    uint8_t entry[32];
    assert(proc_entry(entry, sizeof entry, "self", 4) == 16 && entry[4] == 16 && entry[6] == 4 &&
           entry[7] == 4 && !strcmp((char *)entry + 8, "self"));
    assert(proc_entry(entry, 12, "self", 4) == 0);
}

int main(void)
{
    proc_files();
    lengths();
    unpack();
    terminal_lines();
    puts("PASS: instruction lengths; SHA-256, gzip and tar; terminal line editing; /proc text, for "
         "the native "
         "Linux runner");
    return 0;
}
