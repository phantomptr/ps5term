/* PS5Term - what a terminal does to typed input before a program reads it (a "line
 * discipline"), for lxrun's pseudo-terminals: carriage return to line feed, echo, collecting
 * a line with erase, word erase and kill, end of input, and the keys that become signals.
 * Plain C with no system calls, so it is tested on a computer (tests/native-linux).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5TERM_LINEDISC_H
#define PS5TERM_LINEDISC_H
#include <stddef.h>
#include <stdint.h>

/* Linux's flag bits and control-character places, the ones used here. */
enum { LD_ISTRIP = 0x20, LD_INLCR = 0x40, LD_IGNCR = 0x80, LD_ICRNL = 0x100 };        /* iflag */
enum { LD_OPOST = 0x1, LD_ONLCR = 0x4 };                                              /* oflag */
enum { LD_ISIG = 0x1, LD_ICANON = 0x2, LD_ECHO = 0x8, LD_ECHOE = 0x10, LD_ECHONL = 0x40, LD_NOFLSH = 0x80, LD_ECHOCTL = 0x200, LD_IEXTEN = 0x8000 }; /* lflag */
enum { LD_VINTR = 0, LD_VQUIT = 1, LD_VERASE = 2, LD_VKILL = 3, LD_VEOF = 4, LD_VSUSP = 10, LD_VEOL = 11, LD_VWERASE = 14, LD_VEOL2 = 16 };

struct linedisc {
    uint32_t iflag, oflag, lflag;
    const uint8_t *cc;     /* 19 control characters */
    uint8_t *typed;        /* the line being typed */
    uint16_t *held, room;  /* how much of it there is, and how much there can be */
    void *context;
    void (*to_reader)(void *context, const uint8_t *bytes, size_t size); /* input the program may now read */
    void (*echo)(void *context, const uint8_t *bytes, size_t size);      /* what the typist sees */
    void (*signal)(void *context, int linux_signal);                     /* 2 interrupt, 3 quit, 20 suspend */
};

static void linedisc_echo(const struct linedisc *t, uint8_t byte)
{
    uint8_t out[2];
    size_t n = 0;
    if (!(t->lflag & LD_ECHO) && !(byte == '\n' && (t->lflag & LD_ECHONL))) return;
    if (byte == '\n') { if ((t->oflag & (LD_OPOST | LD_ONLCR)) == (LD_OPOST | LD_ONLCR)) out[n++] = '\r'; out[n++] = '\n'; }
    else if (((byte < 32 && byte != '\t') || byte == 127) && (t->lflag & LD_ECHOCTL)) { out[n++] = '^'; out[n++] = byte ^ 64; }
    else out[n++] = byte;
    t->echo(t->context, out, n);
}
/* Take back the last character typed (all the bytes of it, if it is UTF-8). */
static void linedisc_rub(const struct linedisc *t)
{
    if (!*t->held) return;
    uint8_t gone = t->typed[--*t->held];
    if ((gone & 0xc0) == 0x80) { while (*t->held && (t->typed[*t->held - 1] & 0xc0) == 0x80) --*t->held; if (*t->held) --*t->held; }
    if ((t->lflag & (LD_ECHO | LD_ECHOE)) == (LD_ECHO | LD_ECHOE))
        t->echo(t->context, (const uint8_t *)"\b \b\b \b", ((gone < 32 && gone != '\t') || gone == 127) && (t->lflag & LD_ECHOCTL) ? 6 : 3);
}
static void linedisc_input(const struct linedisc *t, const uint8_t *bytes, size_t size)
{
    uint8_t plain[1024];
    size_t ready = 0;
    for (size_t i = 0; i < size; i++) {
        uint8_t c = bytes[i];
        if (t->iflag & LD_ISTRIP) c &= 0x7f;
        if (c == '\r') { if (t->iflag & LD_IGNCR) continue; if (t->iflag & LD_ICRNL) c = '\n'; }
        else if (c == '\n' && (t->iflag & LD_INLCR)) c = '\r';
        if ((t->lflag & LD_ISIG) && c && (c == t->cc[LD_VINTR] || c == t->cc[LD_VQUIT] || c == t->cc[LD_VSUSP])) {
            if (!(t->lflag & LD_NOFLSH)) { *t->held = 0; ready = 0; }
            t->signal(t->context, c == t->cc[LD_VINTR] ? 2 : c == t->cc[LD_VQUIT] ? 3 : 20); /* first: the echo is only for show */
            linedisc_echo(t, c);
            continue;
        }
        if (!(t->lflag & LD_ICANON)) { /* as it comes */
            if (ready == sizeof plain) { t->to_reader(t->context, plain, ready); ready = 0; }
            plain[ready++] = c;
            linedisc_echo(t, c);
            continue;
        }
        if (c && c == t->cc[LD_VERASE]) { linedisc_rub(t); continue; }
        if (c && c == t->cc[LD_VKILL]) { while (*t->held) linedisc_rub(t); continue; }
        if (c && c == t->cc[LD_VWERASE] && (t->lflag & LD_IEXTEN)) {
            while (*t->held && t->typed[*t->held - 1] == ' ') linedisc_rub(t);
            while (*t->held && t->typed[*t->held - 1] != ' ') linedisc_rub(t);
            continue;
        }
        if (c && c == t->cc[LD_VEOF]) { /* end of input: what is typed goes as it is; with nothing typed, the mark itself, which the reading side turns into "end" */
            if (*t->held) t->to_reader(t->context, t->typed, *t->held); else t->to_reader(t->context, &c, 1);
            *t->held = 0;
            continue;
        }
        if (*t->held + 1u < t->room || (c == '\n' && *t->held < t->room)) t->typed[(*t->held)++] = c; /* a full line still takes its end */
        else if (c != '\n') continue;                                                              /* no room: not taken, not echoed */
        linedisc_echo(t, c);
        if (c == '\n' || (c && (c == t->cc[LD_VEOL] || c == t->cc[LD_VEOL2]))) { t->to_reader(t->context, t->typed, *t->held); *t->held = 0; }
    }
    if (ready) t->to_reader(t->context, plain, ready);
}
#endif
