/* PS5Term - x86len.h: how long an x86-64 instruction is, and whether it can be moved.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * lxrun walks a program's code one instruction at a time to find its system calls (the two
 * bytes of `syscall` also occur inside other instructions, so looking for the bytes alone
 * would damage programs), and moves a few neighbouring instructions into a stub. This is a
 * length decoder, not a disassembler: it knows which opcodes carry a ModRM byte and which
 * immediates, which is all that the length depends on.
 */
#ifndef PS5TERM_X86LEN_H
#define PS5TERM_X86LEN_H
#include <stddef.h>
#include <stdint.h>

enum {
    X86_BRANCH = 1,  /* changes the flow: jump, call, return, loop (not movable as it is) */
    X86_RET = 2,     /* a plain `ret` */
    X86_BAD = 4,     /* not an instruction this decoder knows; length 1 is assumed */
    X86_SYSCALL = 8, /* `syscall` */
};
struct x86_insn {
    unsigned length;   /* bytes */
    unsigned rip_disp; /* offset of a 32-bit displacement relative to the next instruction; 0 = none */
    unsigned flags;
};

/* Bytes after the ModRM byte that belong to the address (SIB, displacement); *rip gets the
 * offset (from the ModRM byte) of a rip-relative displacement, if there is one. */
static inline unsigned x86_modrm_extra(const uint8_t *modrm, size_t left, unsigned *rip)
{
    unsigned mod, rm, extra = 0;
    if (left < 1) return 0;
    mod = modrm[0] >> 6; rm = modrm[0] & 7;
    if (mod == 3) return 0;
    if (rm == 4) {
        extra = 1;
        if (mod == 0 && left >= 2 && (modrm[1] & 7) == 5) extra += 4;
    } else if (mod == 0 && rm == 5) {
        if (rip) *rip = 1;
        return 4;
    }
    if (mod == 1) extra += 1;
    if (mod == 2) extra += 4;
    return extra;
}

/* Whether a two-byte (0f xx) opcode, or the same opcode under a VEX/EVEX prefix in that
 * map, is followed by a one-byte immediate. */
static inline int x86_0f_imm8(unsigned op)
{
    return (op >= 0x70 && op <= 0x73) || op == 0xa4 || op == 0xac || op == 0xba || op == 0xc2 || op == 0xc4 || op == 0xc5 ||
           op == 0xc6 || op == 0x0f;
}

static inline struct x86_insn x86_decode(const uint8_t *p, size_t left)
{
    struct x86_insn out = {1, 0, 0};
    size_t at = 0;
    int operand16 = 0, address32 = 0, rex_w = 0, plain = 1;
    unsigned op, rip = 0, extra, imm = 0;
#define X86_NEED(n) do { if (at + (n) > left) { out.flags = X86_BAD; out.length = 1; return out; } } while (0)
    for (;;) { /* legacy prefixes */
        X86_NEED(1);
        op = p[at];
        if (op == 0x66) operand16 = 1;
        else if (op == 0x67) address32 = 1;
        else if (op != 0xf0 && op != 0xf2 && op != 0xf3 && op != 0x2e && op != 0x36 && op != 0x3e && op != 0x26 && op != 0x64 && op != 0x65) break;
        at++; plain = 0;
        if (at > 14) { out.flags = X86_BAD; return out; }
    }
    if ((op & 0xf0) == 0x40) { rex_w = op >> 3 & 1; at++; X86_NEED(1); op = p[at]; }
    if (rex_w) operand16 = 0; /* with both, the 64-bit form wins: its immediates are four bytes */
    at++;
    if (op == 0xc5 || op == 0xc4 || op == 0x62) { /* VEX2, VEX3, EVEX: prefix bytes, opcode, ModRM */
        unsigned map = 1;
        if (op == 0xc5) { X86_NEED(1); at += 1; }
        else if (op == 0xc4) { X86_NEED(2); map = p[at] & 0x1f; at += 2; }
        else { X86_NEED(3); map = p[at] & 7; at += 3; }
        X86_NEED(1);
        op = p[at++];
        if (map == 1 && op == 0x77) { out.length = (unsigned)at; return out; } /* vzeroupper, vzeroall */
        X86_NEED(1);
        extra = x86_modrm_extra(p + at, left - at, &rip);
        if (rip) out.rip_disp = (unsigned)at + 1;
        at += 1 + extra;
        if (map == 3 || (map == 1 && x86_0f_imm8(op))) at += 1;
        X86_NEED(0);
        out.length = (unsigned)at;
        return out;
    }
    if (op == 0x8f && at < left && (p[at] & 0x1f) >= 8) { /* XOP: like VEX3; map 8 adds a byte, map 10 four */
        unsigned map = p[at] & 0x1f;
        X86_NEED(4);
        at += 3; /* two prefix bytes, the opcode */
        extra = x86_modrm_extra(p + at, left - at, &rip);
        if (rip) out.rip_disp = (unsigned)at + 1;
        at += 1 + extra + (map == 8 ? 1 : map == 10 ? 4 : 0);
        X86_NEED(0);
        out.length = (unsigned)at;
        return out;
    }
    if (op == 0x0f) {
        X86_NEED(1);
        op = p[at++];
        if (op == 0x38 || op == 0x3a) { /* three-byte opcodes: always ModRM; 0f 3a adds a byte */
            int has_imm = op == 0x3a;
            X86_NEED(2);
            at++;
            extra = x86_modrm_extra(p + at, left - at, &rip);
            if (rip) out.rip_disp = (unsigned)at + 1;
            at += 1 + extra + (has_imm ? 1 : 0);
            X86_NEED(0);
            out.length = (unsigned)at;
            return out;
        }
        if (op == 0x05) { out.length = (unsigned)at; if (plain && at == 2) out.flags = X86_SYSCALL; return out; }
        if ((op >= 0x80 && op <= 0x8f)) { at += 4; X86_NEED(0); out.length = (unsigned)at; out.flags = X86_BRANCH; return out; } /* jcc rel32 */
        if (op == 0x06 || op == 0x07 || op == 0x08 || op == 0x09 || op == 0x0b || op == 0x0e || (op >= 0x30 && op <= 0x37) || op == 0x77 ||
            op == 0xa0 || op == 0xa1 || op == 0xa2 || op == 0xa8 || op == 0xa9 || op == 0xaa || (op >= 0xc8 && op <= 0xcf)) {
            out.length = (unsigned)at;
            if (op == 0x07 || op == 0x34 || op == 0x35) out.flags = X86_BRANCH; /* sysret, sysenter, sysexit */
            return out;
        }
        if (op == 0x04 || op == 0x0a || op == 0x0c || op == 0x24 || op == 0x25 || op == 0x26 || op == 0x27 || op == 0x36 || op == 0x39 ||
            (op >= 0x3b && op <= 0x3f) || op == 0x7a || op == 0x7b || op == 0xa6 || op == 0xa7) {
            out.flags = X86_BAD; out.length = 1; return out;
        }
        X86_NEED(1);
        extra = x86_modrm_extra(p + at, left - at, &rip);
        if (rip) out.rip_disp = (unsigned)at + 1;
        at += 1 + extra;
        if (x86_0f_imm8(op)) at += 1;
        X86_NEED(0);
        out.length = (unsigned)at;
        return out;
    }
    /* one-byte opcodes */
    {
        int modrm = 0;
        if (op < 0x40) {
            unsigned low = op & 7;
            if (low < 4) modrm = 1;
            else if (low == 4) imm = 1;
            else if (low == 5) imm = operand16 ? 2 : 4;
            else { out.flags = X86_BAD; out.length = 1; return out; } /* 06, 07, 0e, 16, 17, 1e, 1f, 27, 2f, 37, 3f */
        } else if (op >= 0x50 && op <= 0x5f) {
        } else if (op == 0x63) modrm = 1;
        else if (op == 0x68) imm = operand16 ? 2 : 4;
        else if (op == 0x69) { modrm = 1; imm = operand16 ? 2 : 4; }
        else if (op == 0x6a) imm = 1;
        else if (op == 0x6b) { modrm = 1; imm = 1; }
        else if (op >= 0x6c && op <= 0x6f) {
        } else if (op >= 0x70 && op <= 0x7f) { imm = 1; out.flags = X86_BRANCH; }
        else if (op == 0x80 || op == 0x83) { modrm = 1; imm = 1; }
        else if (op == 0x81) { modrm = 1; imm = operand16 ? 2 : 4; }
        else if (op >= 0x84 && op <= 0x8f) modrm = 1;
        else if (op >= 0x90 && op <= 0x99) {
        } else if (op >= 0x9b && op <= 0x9f) {
        } else if (op >= 0xa0 && op <= 0xa3) imm = address32 ? 4 : 8;
        else if (op >= 0xa4 && op <= 0xa7) {
        } else if (op == 0xa8) imm = 1;
        else if (op == 0xa9) imm = operand16 ? 2 : 4;
        else if (op >= 0xaa && op <= 0xaf) {
        } else if (op >= 0xb0 && op <= 0xb7) imm = 1;
        else if (op >= 0xb8 && op <= 0xbf) imm = rex_w ? 8 : operand16 ? 2 : 4;
        else if (op == 0xc0 || op == 0xc1) { modrm = 1; imm = 1; }
        else if (op == 0xc2) { imm = 2; out.flags = X86_BRANCH; }
        else if (op == 0xc3) out.flags = X86_BRANCH | X86_RET;
        else if (op == 0xc6) { modrm = 1; imm = 1; }
        else if (op == 0xc7) { modrm = 1; imm = operand16 ? 2 : 4; }
        else if (op == 0xc8) imm = 3;
        else if (op == 0xc9) {
        } else if (op == 0xca) { imm = 2; out.flags = X86_BRANCH; }
        else if (op == 0xcb || op == 0xcf) out.flags = X86_BRANCH;
        else if (op == 0xcc) {
        } else if (op == 0xcd) imm = 1;
        else if (op >= 0xd0 && op <= 0xd3) modrm = 1;
        else if (op == 0xd7) {
        } else if (op >= 0xd8 && op <= 0xdf) modrm = 1;
        else if (op >= 0xe0 && op <= 0xe3) { imm = 1; out.flags = X86_BRANCH; }
        else if (op >= 0xe4 && op <= 0xe7) imm = 1;
        else if (op == 0xe8 || op == 0xe9) { imm = 4; out.flags = X86_BRANCH; }
        else if (op == 0xeb) { imm = 1; out.flags = X86_BRANCH; }
        else if (op >= 0xec && op <= 0xef) {
        } else if (op == 0xf1 || op == 0xf4 || op == 0xf5) {
        } else if (op == 0xf6 || op == 0xf7) {
            modrm = 1;
            X86_NEED(1);
            if ((p[at] >> 3 & 7) < 2) imm = op == 0xf6 ? 1 : operand16 ? 2 : 4;
        } else if (op >= 0xf8 && op <= 0xfd) {
        } else if (op == 0xfe) modrm = 1;
        else if (op == 0xff) {
            modrm = 1;
            X86_NEED(1);
            if ((p[at] >> 3 & 7) >= 2 && (p[at] >> 3 & 7) <= 5) out.flags = X86_BRANCH; /* call, jmp through a register or memory */
        } else { out.flags = X86_BAD; out.length = 1; return out; } /* 60, 61, 82, 9a, c4/c5/62 handled above, ce, d4, d5, d6, ea */
        if (modrm) {
            X86_NEED(1);
            extra = x86_modrm_extra(p + at, left - at, &rip);
            if (rip) out.rip_disp = (unsigned)at + 1;
            at += 1 + extra;
        }
        at += imm;
        X86_NEED(0);
        out.length = (unsigned)at;
        return out;
    }
#undef X86_NEED
}
#endif
