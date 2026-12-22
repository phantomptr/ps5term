/* PS5Term - lxrun: run a static x86-64 Linux program directly on the PS5's CPU.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * EXPERIMENTAL. Started with PS5Term's `run` (through the ELF loader on port 9021):
 *     run /data/ps5term/bin/lxrun.elf /data/linux/busybox echo hello
 * The program's code runs natively. Its Linux system calls cannot reach the PS5's kernel as
 * they are (same instruction, different meaning), so each `syscall` instruction in the loaded
 * program is replaced with an illegal instruction; the trap handler reads the request from
 * the saved registers, answers it with the PS5's own calls, and resumes after it.
 *
 * Measured on firmware 13.60 (docs/research/2026-12-21-native-execution-probe.md): a
 * loader-started process has writable+executable memory, a usable signal context and a
 * settable thread pointer. Limits of this version: one thread, no fork/exec, no signals for
 * the program, static programs only, a small set of system calls (the rest answer ENOSYS and
 * are listed with LXRUN_TRACE=1).
 */
#include <dirent.h>
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

/* The saved registers in the signal context, in 8-byte words (firmware 13.60, measured). */
enum { R_RDI = 0x48 / 8, R_RSI = 0x50 / 8, R_RDX = 0x58 / 8, R_R8 = 0x68 / 8, R_R9 = 0x70 / 8,
       R_RAX = 0x78 / 8, R_R10 = 0x90 / 8, R_RIP = 0xe0 / 8 };

static uint64_t host_fs, guest_fs;
static int trace;
static uint8_t *image; static size_t image_size;      /* the loaded program */
static uint8_t *patched;                              /* one bit per byte: was a syscall here */
static uint8_t *heap; static size_t heap_used, heap_size = 256u << 20;

/* A PS5 system call made directly. The kernel returns with rcx, r8-r11 and rdx changed (rdx
 * is the second return value), and may change the argument registers: all are declared, or
 * the compiler keeps live values in them across the call. */
static long raw3(long n, long a, long b, long c)
{
    long r;
    __asm__ volatile("syscall" : "=a"(r), "+D"(a), "+S"(b), "+d"(c) : "a"(n) : "rcx", "r8", "r9", "r10", "r11", "memory", "cc");
    return r;
}

/* The thread pointer, read and set through the kernel (sysarch 165; AMD64_GET_FSBASE 128,
 * AMD64_SET_FSBASE 129). The instructions that do this from user code (rdfsbase, wrfsbase)
 * are not usable: on firmware 13.60 they work on some CPU cores and trap on others, and the
 * kernel reloads its own record whenever it re-enters the program after a trap. */
static uint64_t get_fs(void)
{
    uint64_t value = 0;
    raw3(165, 128, (long)&value, 0);
    return value;
}
static void set_fs(uint64_t value)
{
    raw3(165, 129, (long)&value, 0);
}

/* FreeBSD errno -> Linux errno (they agree up to 34). */
static long lx_errno(int e)
{
    switch (e) {
    case EAGAIN: return 11; case EDEADLK: return 35; case ENAMETOOLONG: return 36; case ENOLCK: return 37;
    case ENOSYS: return 38; case ENOTEMPTY: return 39; case ELOOP: return 40; case ENOTSOCK: return 88;
    case EOPNOTSUPP: return 95; case EADDRINUSE: return 98; case ECONNREFUSED: return 111;
    case ETIMEDOUT: return 110; case EINPROGRESS: return 115; case ENOTCONN: return 107;
    case EOVERFLOW: return 75; case EILSEQ: return 84; case ENOBUFS: return 105;
    default: return e <= 34 ? e : 5; /* EIO for the rest */
    }
}
static long result(long value) { return value < 0 ? -lx_errno(errno) : value; }

static int open_flags(int lx)
{
    int f = lx & 3;
    if (lx & 0x40) f |= O_CREAT; if (lx & 0x80) f |= O_EXCL; if (lx & 0x200) f |= O_TRUNC;
    if (lx & 0x400) f |= O_APPEND; if (lx & 0x800) f |= O_NONBLOCK; if (lx & 0x10000) f |= O_DIRECTORY;
    if (lx & 0x20000) f |= O_NOFOLLOW; if (lx & 0x80000) f |= O_CLOEXEC;
    return f;
}
struct lx_stat { uint64_t dev, ino, nlink; uint32_t mode, uid, gid, pad; uint64_t rdev; int64_t size, blksize, blocks;
                 int64_t atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns; int64_t unused[3]; };
static void put_stat(struct lx_stat *out, const struct stat *in)
{
    memset(out, 0, sizeof *out);
    out->dev = in->st_dev; out->ino = in->st_ino; out->nlink = in->st_nlink; out->mode = in->st_mode;
    out->uid = in->st_uid; out->gid = in->st_gid; out->rdev = in->st_rdev; out->size = in->st_size;
    out->blksize = in->st_blksize; out->blocks = in->st_blocks;
    out->atime = in->st_atim.tv_sec; out->atime_ns = in->st_atim.tv_nsec;
    out->mtime = in->st_mtim.tv_sec; out->mtime_ns = in->st_mtim.tv_nsec;
    out->ctime = in->st_ctim.tv_sec; out->ctime_ns = in->st_ctim.tv_nsec;
}
struct lx_utsname { char f[6][65]; };

/* Directory entries. The PS5 hands them out in blocks (64 KiB is needed on some of its
 * filesystems) of records: u32 file number, u16 record length, u8 type, u8 name length,
 * name. A Linux program asks with a much smaller buffer, so one block is kept and served
 * across calls, each record rewritten as Linux's (u64 number, i64 offset, u16 length, u8
 * type, name). One directory is read at a time, which is how ls and find do it. */
static long lx_getdents64(int fd, uint8_t *out, size_t capacity)
{
    static char block[65536];
    static int block_fd = -1, block_used, block_at;
    size_t used = 0;
    for (;;) {
        if (block_fd != fd || block_at >= block_used) {
            long base = 0;
            int got = getdirentries(fd, block, sizeof block, &base);
            if (got < 0) return used ? (long)used : -lx_errno(errno);
            block_fd = fd; block_used = got; block_at = 0;
            if (got == 0) return (long)used;
        }
        while (block_at + 8 <= block_used) {
            const uint8_t *record = (const uint8_t *)block + block_at;
            uint32_t number; memcpy(&number, record, 4);
            unsigned length = record[4] | (unsigned)record[5] << 8, name = record[7];
            if (length < 12 || block_at + (int)length > block_used || 8 + name >= length) { block_at = block_used; break; }
            size_t need = (19 + name + 1 + 7) & ~7ul;
            if (used + need > capacity) return used ? (long)used : -22;
            if (number) {
                uint64_t ino = number; int64_t off = 0; uint16_t reclen = (uint16_t)need;
                memcpy(out + used, &ino, 8); memcpy(out + used + 8, &off, 8); memcpy(out + used + 16, &reclen, 2);
                out[used + 18] = record[6]; memcpy(out + used + 19, record + 8, name); memset(out + used + 19 + name, 0, need - 19 - name);
                used += need;
            }
            block_at += (int)length;
        }
        if (used) return (long)used;
    }
}

/* Memory. The PS5 maps memory in 16 KiB pages; Linux programs think in 4 KiB. A request
 * that lines up with the PS5's pages is passed on. One that does not (a 4 KiB guard page in
 * the middle of a heap, a file mapped at a 4 KiB offset) is answered inside memory that is
 * already there: guards and partial unmaps are skipped (they only catch bugs), partial
 * mappings are made readable and writable and filled in. Files are always copied in, never
 * shared. */
#define HOST_PAGE 0x4000ul
static uint64_t page_down(uint64_t v) { return v & ~(HOST_PAGE - 1); }
static uint64_t page_up(uint64_t v) { return (v + HOST_PAGE - 1) & ~(HOST_PAGE - 1); }
static long fill(uint8_t *to, uint64_t len, int fd, int64_t off)
{
    if (fd < 0) { memset(to, 0, len); return 0; }
    for (uint64_t done = 0; done < len;) {
        ssize_t got = pread(fd, to + done, len - done, (off_t)(off + (int64_t)done));
        if (got < 0) return -lx_errno(errno);
        if (got == 0) { memset(to + done, 0, len - done); break; }
        done += (uint64_t)got;
    }
    return 0;
}
static long lx_mmap(uint64_t addr, uint64_t len, int prot, int lx, int fd, int64_t off)
{
    if (!len) return -22;
    if (lx & 0x20) fd = -1; /* MAP_ANONYMOUS */
    prot &= 7;
    if (!(lx & 0x10)) { /* anywhere: whole PS5 pages, filled if it is a file */
        uint8_t *p = mmap(NULL, page_up(len), fd < 0 ? prot : PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (p == MAP_FAILED) return -lx_errno(errno);
        if (fd >= 0) {
            long r = fill(p, len, fd, off);
            if (r) { munmap(p, page_up(len)); return r; }
            if (prot != (PROT_READ | PROT_WRITE)) mprotect(p, page_up(len), prot | PROT_READ);
        }
        return (long)p;
    }
    if (!(addr & (HOST_PAGE - 1)) && !(len & (HOST_PAGE - 1))) { /* fixed, on PS5 page lines */
        uint8_t *p = mmap((void *)addr, len, fd < 0 ? prot : PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0);
        if (p == MAP_FAILED) return -lx_errno(errno);
        if (fd >= 0) { long r = fill(p, len, fd, off); if (r) return r; if (prot != (PROT_READ | PROT_WRITE)) mprotect(p, len, prot | PROT_READ); }
        return (long)p;
    }
    if (!prot) return (long)addr; /* a guard inside a PS5 page: skipped */
    /* fixed, inside PS5 pages: make them usable and fill the range */
    if (mprotect((void *)page_down(addr), page_up(addr + len) - page_down(addr), PROT_READ | PROT_WRITE | (prot & PROT_EXEC)) != 0) {
        uint8_t *p = mmap((void *)page_down(addr), page_up(addr + len) - page_down(addr), PROT_READ | PROT_WRITE | (prot & PROT_EXEC),
                          MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0);
        if (p == MAP_FAILED) return -lx_errno(errno);
    }
    long r = fill((uint8_t *)addr, len, fd, off);
    return r ? r : (long)addr;
}
static long lx_mprotect(uint64_t addr, uint64_t len, int prot)
{
    prot &= 7;
    if (!(addr & (HOST_PAGE - 1)) && !(len & (HOST_PAGE - 1))) return result(mprotect((void *)addr, len, prot));
    if (!(prot & (PROT_WRITE | PROT_EXEC)) ) return 0; /* taking rights away from part of a PS5 page: skipped */
    return result(mprotect((void *)page_down(addr), page_up(addr + len) - page_down(addr), prot | PROT_READ | PROT_WRITE));
}
static long lx_munmap(uint64_t addr, uint64_t len)
{
    if ((addr & (HOST_PAGE - 1)) || (len & (HOST_PAGE - 1))) {
        uint64_t first = page_up(addr), last = page_down(addr + len); /* only the whole PS5 pages inside */
        if (last > first) munmap((void *)first, last - first);
        return 0;
    }
    return result(munmap((void *)addr, len));
}

static long do_syscall(long n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    struct stat st;
    switch (n) {
    case 0: return result(read((int)a, (void *)b, c));
    case 1: return result(write((int)a, (void *)b, c));
    case 2: return result(open((const char *)a, open_flags((int)b), (int)c));
    case 3: return (int)a <= 2 ? 0 : result(close((int)a));
    case 4: if (stat((const char *)a, &st)) return -lx_errno(errno); put_stat((void *)b, &st); return 0;
    case 5: if (fstat((int)a, &st)) return -lx_errno(errno); put_stat((void *)b, &st); return 0;
    case 6: if (lstat((const char *)a, &st)) return -lx_errno(errno); put_stat((void *)b, &st); return 0;
    case 8: return result(lseek((int)a, (off_t)b, (int)c));
    case 9: return lx_mmap(a, b, (int)c, (int)d, (int)e, (int64_t)f);
    case 10: return lx_mprotect(a, b, (int)c);
    case 11: return lx_munmap(a, b);
    case 12: { /* brk: a fixed reservation; never below its start */
        uint64_t start = (uint64_t)heap, top = start + heap_used;
        if (a >= start && a <= start + heap_size) { heap_used = a - start; top = a; }
        return (long)top; }
    case 13: case 14: return 0;                      /* rt_sigaction, rt_sigprocmask: accepted, unused */
    case 16: return -25;                             /* ioctl: not a terminal */
    case 17: return result(pread((int)a, (void *)b, c, (off_t)d));
    case 18: return result(pwrite((int)a, (const void *)b, c, (off_t)d));
    case 19: return result(readv((int)a, (const struct iovec *)b, (int)c));
    case 20: return result(writev((int)a, (const struct iovec *)b, (int)c));
    case 32: return result(dup((int)a));
    case 33: case 292: return (int)a == (int)b ? (long)b : result(dup2((int)a, (int)b)); /* dup2, dup3 */
    case 35: { const int64_t *want = (const int64_t *)a; struct timespec ts = {want[0], want[1]}; return result(nanosleep(&ts, NULL)); }
    case 74: case 75: return result(fsync((int)a));
    case 77: return result(ftruncate((int)a, (off_t)b));
    case 82: return result(rename((const char *)a, (const char *)b));
    case 90: return result(chmod((const char *)a, (mode_t)b));
    case 91: return result(fchmod((int)a, (mode_t)b));
    case 95: return umask((mode_t)a);
    case 96: { struct timeval tv; gettimeofday(&tv, NULL); if (a) { ((int64_t *)a)[0] = tv.tv_sec; ((int64_t *)a)[1] = tv.tv_usec; } return 0; }
    case 280: return 0; /* utimensat: accepted, times unchanged */
    case 21: return result(access((const char *)a, (int)b));
    case 39: return getpid();
    case 60: case 231: set_fs(host_fs); fflush(NULL); _exit((int)a);
    case 63: { struct lx_utsname *u = (void *)a; memset(u, 0, sizeof *u);
        strcpy(u->f[0], "Linux"); strcpy(u->f[1], "ps5"); strcpy(u->f[2], "6.1.0-ps5term-native");
        strcpy(u->f[3], "#1"); strcpy(u->f[4], "x86_64"); return 0; }
    case 72: return (int)b == 1 || (int)b == 3 ? 0 : (int)b == 2 || (int)b == 4 ? 0 : -22; /* fcntl get/set flags */
    case 79: return getcwd((char *)a, b) ? (long)strlen((char *)a) + 1 : -lx_errno(errno);
    case 80: return result(chdir((const char *)a));
    case 83: return result(mkdir((const char *)a, (mode_t)b));
    case 84: return result(rmdir((const char *)a));
    case 87: return result(unlink((const char *)a));
    case 89: return result(readlink((const char *)a, (char *)b, c));
    case 102: case 104: case 107: case 108: return 0; /* uid, gid, euid, egid: root, as Linux sees it */
    case 110: return 1;                              /* getppid */
    case 158: if (a == 0x1002) { guest_fs = b; return 0; } return -22; /* arch_prctl ARCH_SET_FS */
    case 186: case 218: return getpid();             /* gettid, set_tid_address */
    case 201: { time_t now = time(NULL); if (a) *(int64_t *)a = now; return now; }
    case 217: return lx_getdents64((int)a, (uint8_t *)b, c);
    case 228: { struct timespec ts; if (clock_gettime(a == 1 ? CLOCK_MONOTONIC : CLOCK_REALTIME, &ts)) return -lx_errno(errno);
        ((int64_t *)b)[0] = ts.tv_sec; ((int64_t *)b)[1] = ts.tv_nsec; return 0; }
    case 257: return result(open((const char *)b, open_flags((int)c), (int)d)); /* openat: paths as given */
    case 262: if (((const char *)b)[0] == 0 ? fstat((int)a, &st) : ((int)d & 0x100 ? lstat : stat)((const char *)b, &st)) return -lx_errno(errno);
        put_stat((void *)c, &st); return 0;
    case 318: { uint8_t *out = (void *)a; for (uint64_t i = 0; i < b; i++) out[i] = (uint8_t)arc4random(); return (long)b; }
    default:
        if (trace) { char line[64]; int size = snprintf(line, sizeof line, "[lxrun: system call %ld not provided]\n", n); write(2, line, (size_t)size); }
        return -38;
    }
}

/* The program's floating-point and vector registers, kept across the handler (a Linux
 * system call preserves them; our own code and the C library do not). */
uint8_t fpu_state[512] __attribute__((aligned(64), used));

/* Resume the program from a saved context: its registers, flags and stack, then a jump to
 * its next instruction. The two scratch words sit below the 128-byte red zone the Linux ABI
 * lets a function use under its stack pointer. */
__attribute__((naked, noreturn)) static void resume(uint64_t *context)
{
    __asm__("fxrstor64 fpu_state(%rip)\n"
            "mov 0xf8(%rdi), %rsp\n"
            "mov 0xe0(%rdi), %rax\n mov %rax, -0x100(%rsp)\n"
            "mov 0xf0(%rdi), %rax\n mov %rax, -0x108(%rsp)\n"
            "lea -0x108(%rsp), %rsp\n popfq\n"
            "mov 0x78(%rdi), %rax\n mov 0x80(%rdi), %rbx\n mov 0x60(%rdi), %rcx\n mov 0x58(%rdi), %rdx\n"
            "mov 0x50(%rdi), %rsi\n mov 0x88(%rdi), %rbp\n mov 0x68(%rdi), %r8\n mov 0x70(%rdi), %r9\n"
            "mov 0x90(%rdi), %r10\n mov 0x98(%rdi), %r11\n mov 0xa0(%rdi), %r12\n mov 0xa8(%rdi), %r13\n"
            "mov 0xb0(%rdi), %r14\n mov 0xb8(%rdi), %r15\n mov 0x48(%rdi), %rdi\n"
            "lea 0x100(%rsp), %rsp\n"
            "jmp *-0x100(%rsp)\n");
}

/* Entered straight from the kernel (installed with a raw sigaction, so no library wrapper
 * runs first). The program's thread pointer is live here: switch to ours before anything
 * that uses thread-local data, and back before resuming. */
static void on_trap(int sig, void *info, uint64_t *context)
{
    (void)sig; (void)info;
    __asm__ volatile("fxsave64 fpu_state(%rip)");
    uint64_t live = get_fs();
    set_fs(host_fs);
    uint8_t *at = (uint8_t *)context[R_RIP];
    size_t offset = (size_t)(at - image);
    if (at < image || offset >= image_size || !(patched[offset >> 3] & (1u << (offset & 7)))) {
        char message[120];
        int size = snprintf(message, sizeof message, "[lxrun: illegal instruction at +0x%zx: %02x %02x %02x %02x %02x %02x]\n", offset,
                            at[0], at[1], at[2], at[3], at[4], at[5]);
        write(2, message, (size_t)size); fflush(NULL); _exit(132);
    }
    guest_fs = live;
    long number = (long)context[R_RAX];
    if (trace > 1) {
        char line[140];
        int size = snprintf(line, sizeof line, "[fs %llx: %ld(%llx, %llx, %llx) at +0x%zx", (unsigned long long)live, number, (unsigned long long)context[R_RDI],
                            (unsigned long long)context[R_RSI], (unsigned long long)context[R_RDX], offset);
        write(2, line, (size_t)size);
    }
    long answer = do_syscall(number, context[R_RDI], context[R_RSI], context[R_RDX], context[R_R10], context[R_R8],
                             context[R_R9]);
    if (trace > 1) {
        char line[40];
        int size = snprintf(line, sizeof line, " = %ld]\n", answer);
        write(2, line, (size_t)size);
    }
    context[R_RAX] = (uint64_t)answer;
    context[R_RIP] += 2;
    /* Returning restores the saved thread pointer: put the program's there (and say that
     * the saved bases are to be used), as well as making it live now. */
    /* Back to the program without the kernel: a normal return from a signal handler puts
     * the thread pointer back to what it was at the trap, which would undo arch_prctl. */
    set_fs(guest_fs);
    resume(context);
}

/* A fault in the program: say where (as an offset in the program, to look up in its
 * disassembly) and end, as a shell would report a crash. */
static void on_fault(int sig, void *info, uint64_t *context)
{
    set_fs(host_fs);
    char line[160];
    uint64_t rip = context[R_RIP], address = *(uint64_t *)((uint8_t *)info + 24);
    int size = snprintf(line, sizeof line, "[lxrun: signal %d at %s+0x%llx, touching %llx]\n", sig,
                        rip >= (uint64_t)image && rip < (uint64_t)image + image_size ? "program" : "runner",
                        (unsigned long long)(rip >= (uint64_t)image && rip < (uint64_t)image + image_size ? rip - (uint64_t)image : rip),
                        (unsigned long long)address);
    write(2, line, (size_t)size);
    _exit(128 + sig);
}

struct elf_header { uint8_t ident[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff;
                    uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct elf_segment { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct raw_sigaction { void *handler; int flags; uint32_t mask[4]; };

static void fail(const char *what) { fprintf(stderr, "lxrun: %s\n", what); exit(126); }

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: lxrun [-t] PROGRAM [ARGUMENTS]  (a static x86-64 Linux program)\n"); return 2; }
    trace = getenv("LXRUN_TRACE") != NULL;
    if (argc > 2 && strcmp(argv[1], "-t") == 0) { trace = 2; argv++; argc--; } /* -t: list every system call */
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { perror(argv[1]); return 127; }
    struct elf_header head;
    if (read(fd, &head, sizeof head) != sizeof head || memcmp(head.ident, "\177ELF\2\1", 6) != 0 || head.machine != 62 ||
        (head.type != 2 && head.type != 3) || head.phentsize != sizeof(struct elf_segment) || head.phnum > 32)
        fail("not a 64-bit x86 Linux program");
    struct elf_segment segments[32];
    if (pread(fd, segments, sizeof(struct elf_segment) * head.phnum, (off_t)head.phoff) != (ssize_t)(sizeof(struct elf_segment) * head.phnum))
        fail("cannot read the program's segments");
    uint64_t low = ~0ull, high = 0;
    for (int i = 0; i < head.phnum; i++) {
        if (segments[i].type == 3) fail("needs a dynamic loader: only static programs run");
        if (segments[i].type != 1) continue;
        if (segments[i].vaddr < low) low = segments[i].vaddr & ~0xffful;
        if (segments[i].vaddr + segments[i].memsz > high) high = segments[i].vaddr + segments[i].memsz;
    }
    if (high <= low) fail("no loadable segments");
    image_size = (size_t)((high - low + 0xfff) & ~0xffful);
    /* A fixed-address program goes where it asks, if that is free; a position-independent one anywhere. */
    image = mmap(head.type == 2 ? (void *)low : NULL, image_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                 MAP_ANON | MAP_PRIVATE | (head.type == 2 ? MAP_FIXED | MAP_EXCL : 0), -1, 0);
    if (image == MAP_FAILED) fail("cannot place the program in memory");
    patched = calloc(1, image_size / 8 + 1);
    heap = mmap(NULL, heap_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    uint8_t *stack = mmap(NULL, 8u << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (!patched || heap == MAP_FAILED || stack == MAP_FAILED) fail("not enough memory");
    uint64_t bias = (uint64_t)image - low, phdr = 0;
    unsigned calls = 0;
    for (int i = 0; i < head.phnum; i++) {
        struct elf_segment *s = &segments[i];
        if (s->type == 6) phdr = s->vaddr + bias;
        if (s->type != 1) continue;
        uint8_t *to = (uint8_t *)(s->vaddr + bias);
        if (pread(fd, to, s->filesz, (off_t)s->offset) != (ssize_t)s->filesz) fail("cannot read the program");
        if (s->offset <= head.phoff && head.phoff < s->offset + s->filesz && !phdr) phdr = s->vaddr + bias + (head.phoff - s->offset);
        if (!(s->flags & 1)) continue; /* executable segments only */
        for (uint64_t k = 0; k + 1 < s->filesz; k++)
            if (to[k] == 0x0f && to[k + 1] == 0x05) {
                to[k + 1] = 0x0b; /* syscall -> ud2 */
                size_t offset = (size_t)(to + k - image); patched[offset >> 3] |= (uint8_t)(1u << (offset & 7));
                calls++;
            }
    }
    close(fd);
    if (trace) fprintf(stderr, "[lxrun: loaded at %p, %zu bytes, %u system call sites]\n", (void *)image, image_size, calls);
    /* The Linux start-up stack: argc, argv, NULL, envp, NULL, auxiliary values. */
    uint64_t *sp = (uint64_t *)(stack + (8u << 20) - 64);
    static uint8_t random_bytes[16];
    for (int i = 0; i < 16; i++) random_bytes[i] = (uint8_t)arc4random();
    static const char *environment[] = {"PATH=/usr/bin:/bin", "HOME=/data", "TERM=xterm-256color", NULL};
    int nargs = argc - 1, nenv = 3;
    sp -= 2 * 8 + nenv + 1 + nargs + 1 + 1;
    sp = (uint64_t *)((uint64_t)sp & ~0xful);
    uint64_t *p = sp;
    *p++ = (uint64_t)nargs;
    for (int i = 0; i < nargs; i++) *p++ = (uint64_t)argv[i + 1];
    *p++ = 0;
    for (int i = 0; i < nenv; i++) *p++ = (uint64_t)environment[i];
    *p++ = 0;
    uint64_t aux[][2] = {{3, phdr}, {4, sizeof(struct elf_segment)}, {5, head.phnum}, {6, 4096}, {7, 0},
                         {9, head.entry + bias}, {25, (uint64_t)random_bytes}, {0, 0}};
    for (unsigned i = 0; i < sizeof aux / sizeof *aux; i++) { *p++ = aux[i][0]; *p++ = aux[i][1]; }
    fflush(NULL);
    host_fs = guest_fs = get_fs();
    struct raw_sigaction action; memset(&action, 0, sizeof action);
    action.handler = (void *)on_trap; action.flags = 0x40 | 0x10; /* SA_SIGINFO, SA_NODEFER: the handler never returns through the kernel */
    if (raw3(416, SIGILL, (long)&action, 0) != 0) fail("cannot install the trap handler");
    action.handler = (void *)on_fault;
    raw3(416, SIGSEGV, (long)&action, 0); raw3(416, SIGBUS, (long)&action, 0); raw3(416, SIGFPE, (long)&action, 0);
    raw3(416, SIGSYS, (long)&action, 0); raw3(416, SIGTRAP, (long)&action, 0);
    if (trace > 1) { static const char note[] = "[lxrun: starting the program]\n"; write(2, note, sizeof note - 1); }
    uint64_t entry = head.entry + bias;
    __asm__ volatile("mov %0, %%rsp\n xor %%edx, %%edx\n xor %%ebp, %%ebp\n jmp *%1" : : "r"(sp), "r"(entry) : "rdx", "memory");
    __builtin_unreachable();
}
