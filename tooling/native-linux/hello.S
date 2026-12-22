/* A Linux x86-64 program with no library: write a line, exit 7. Test input for lxrun. */
    .globl _start
    .text
_start:
    mov $1, %eax            /* write */
    mov $1, %edi
    lea message(%rip), %rsi
    mov $length, %edx
    syscall
    mov $231, %eax          /* exit_group */
    mov $7, %edi
    syscall
message: .ascii "hello from a Linux x86-64 program, running natively\n"
    .set length, . - message
