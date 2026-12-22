/* PS5Term - a test input for lxrun: a vector register must survive a system call.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Exit status 0 if xmm5 and xmm15 still hold their values after getpid, 1 if not. */
    .globl _start
    .text
_start:
    movdqu  value(%rip), %xmm5
    movdqu  value(%rip), %xmm15
    mov     $39, %eax           /* getpid */
    syscall
    movdqu  value(%rip), %xmm0
    pcmpeqb %xmm0, %xmm5
    pcmpeqb %xmm0, %xmm15
    pand    %xmm15, %xmm5
    pmovmskb %xmm5, %eax
    xor     %edi, %edi
    cmp     $0xffff, %eax
    setne   %dil
    mov     $60, %eax           /* exit */
    syscall
    .section .rodata
value:
    .byte 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16
