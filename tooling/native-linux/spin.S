/* PS5Term - a test input for lxrun: ten million system calls (getpid), then exit 0.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Timed from outside, it gives what one system call costs by the quickest path. */
    .globl _start
    .text
_start:
    mov     $10000000, %ebx
1:  mov     $39, %eax           /* getpid */
    syscall
    dec     %ebx
    jnz     1b
    xor     %edi, %edi
    mov     $60, %eax           /* exit */
    syscall
