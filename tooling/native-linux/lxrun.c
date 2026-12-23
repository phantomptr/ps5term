/* PS5Term - lxrun: run x86-64 Linux programs directly on the PS5's CPU.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * EXPERIMENTAL. Started with PS5Term's `run` (through the ELF loader on port 9021):
 *     run /data/ps5term/bin/lxrun.elf /data/linux/busybox echo hello
 *     run /data/ps5term/bin/lxrun.elf -r /data/linux/alpine /bin/sh -l
 * The program's code runs natively. Its Linux system calls cannot reach the PS5's kernel as
 * they are (same instruction, different meaning), so each `syscall` instruction in code that
 * is loaded is replaced with an illegal instruction; the trap handler reads the request from
 * the saved registers, answers it with the PS5's own calls, and resumes after it.
 *
 * Measured on firmware 13.60 (docs/research/2026-12-21-native-execution-probe.md): a
 * loader-started process has writable+executable memory, a usable signal context, a
 * settable thread pointer and fork. This file provides: static and dynamic programs (the
 * program's own loader, such as musl's, is loaded for it), fork/exec/wait, pipes, signals,
 * a terminal kept in memory (PS5Term is told when to send single keys), sockets, and a root
 * folder (-r) that the program sees as "/", with the PS5's own files under /ps5.
 * Also threads, pseudo-terminals, and a /proc with the processes started from here.
 * Not provided: whatever answers "not provided" under -t.
 */
#include <sys/types.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <netinet/in.h>
#include <sys/mount.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "x86len.h"
#include "unpack.h"
#include "linedisc.h"
#include "procfs.h"

/* The saved registers in the signal context, as indexes of 8-byte words (firmware 13.60,
 * measured: the layout is FreeBSD's, 0x30 bytes further in). */
enum { R_RDI = 0x48 / 8, R_RSI = 0x50 / 8, R_RDX = 0x58 / 8, R_RCX = 0x60 / 8, R_R8 = 0x68 / 8, R_R9 = 0x70 / 8,
       R_RAX = 0x78 / 8, R_RBX = 0x80 / 8, R_RBP = 0x88 / 8, R_R10 = 0x90 / 8, R_R11 = 0x98 / 8, R_R12 = 0xa0 / 8,
       R_R13 = 0xa8 / 8, R_R14 = 0xb0 / 8, R_R15 = 0xb8 / 8, R_RIP = 0xe0 / 8, R_RFLAGS = 0xf0 / 8, R_RSP = 0xf8 / 8 };

#define PATHN 1536
#define HOST_PAGE 0x4000ul
#define STACK_SIZE (8ul << 20)
#define HEAP_SIZE (16ul << 20)

static int trace, is_top = 1, my_pid, group_leader;
static uint8_t *heap; static size_t heap_used;
static uint8_t *stack_now;                             /* the stack the program was started on */
static char root[512]; static size_t root_len;         /* -r: the folder the program sees as "/" */
static char gcwd[PATHN] = "/";                         /* the program's working folder, as it sees it */
static char exe_path[PATHN];                           /* the running program, as it sees it */
static char *fd_paths[1024];                           /* under a root folder: the path each descriptor was opened by */
#define SEEN_ROOM (8u << 20)
static struct { volatile int busy; volatile uint32_t used; } *seen; /* what going through code found, shared by every process (see seen_find) */
static int fp_offset = -1;                             /* where the context keeps the vector registers */
static int fs_slots[4], fs_count;                      /* where it keeps the thread pointer */
static int mask_offset = -1;                           /* where it keeps the signal mask */
static int by_kernel;                                  /* a handler's return can set all three */

/* ---- small helpers --------------------------------------------------------------------- */

/* A PS5 system call made directly. The kernel returns with rcx, r8-r11 and rdx changed, and
 * may change the argument registers: all are declared, or the compiler keeps live values in
 * them across the call. A failure comes back as minus the PS5's error number. */
static long sys6(long n, long a, long b, long c, long d, long e, long f)
{
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    long r;
    __asm__ volatile("syscall\n jnc 1f\n neg %%rax\n 1:"
                     : "=a"(r), "+D"(a), "+S"(b), "+d"(c), "+r"(r10), "+r"(r8), "+r"(r9)
                     : "a"(n) : "rcx", "r11", "memory", "cc");
    return r;
}
#define sys3(n, a, b, c) sys6((n), (long)(a), (long)(b), (long)(c), 0, 0, 0)

/* The thread pointer, read and set through the kernel (sysarch 165; AMD64_GET_FSBASE 128,
 * AMD64_SET_FSBASE 129). The instructions that do this from user code (rdfsbase, wrfsbase)
 * are not usable: on firmware 13.60 they work on some CPU cores and trap on others, and the
 * kernel reloads its own record whenever it re-enters the program after a trap. */
static uint64_t get_fs(void) { uint64_t value = 0; sys3(165, 128, &value, 0); return value; }
static void set_fs(uint64_t value) { sys3(165, 129, &value, 0); }

/* The PS5's own calls this file needs beyond the plainest ones are made by number: the SDK
 * declares more library functions than every firmware provides, and one that is missing
 * stops a program from loading at all, without a word. */
static long k(long r) { if (r < 0) { errno = (int)-r; return -1; } return r; }
#define K(n, a, b, c, d, e, f) k(sys6((n), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f)))
#define accept(s, a, l) (int)K(30, s, a, l, 0, 0, 0)
#define bind(s, a, l) (int)K(104, s, a, l, 0, 0, 0)
#define connect(s, a, l) (int)K(98, s, a, l, 0, 0, 0)
#define fcntl(fd, command, ...) (int)K(92, fd, command, (__VA_ARGS__ + 0), 0, 0, 0)
#define getitimer(w, v) (int)K(86, w, v, 0, 0, 0, 0)
#define setitimer(w, v, o) (int)K(83, w, v, o, 0, 0, 0)
#define getpeername(s, a, l) (int)K(31, s, a, l, 0, 0, 0)
#define getsockname(s, a, l) (int)K(32, s, a, l, 0, 0, 0)
#define getppid() (int)K(39, 0, 0, 0, 0, 0, 0)
#define getsid(p) (int)K(310, p, 0, 0, 0, 0, 0)
#define getsockopt(s, l, n, v, z) (int)K(118, s, l, n, v, z, 0)
#define setsockopt(s, l, n, v, z) (int)K(105, s, l, n, v, z, 0)
#define ioctl(fd, request, argument) (int)K(54, fd, request, argument, 0, 0, 0)
#define kill(p, s) (int)K(37, p, s, 0, 0, 0, 0)
#define listen(s, b) (int)K(106, s, b, 0, 0, 0, 0)
#define poll(f, n, t) (int)K(209, f, n, t, 0, 0, 0)
#define select(n, r, w, x, t) (int)K(93, n, r, w, x, t, 0)
#define preadv(fd, v, n, o) K(289, fd, v, n, o, 0, 0)
#define pwritev(fd, v, n, o) K(290, fd, v, n, o, 0, 0)
#define recvfrom(s, b, n, f, a, l) K(29, s, b, n, f, a, l)
#define sendto(s, b, n, f, a, l) K(133, s, b, n, f, a, l)
#define recvmsg(s, m, f) K(27, s, m, f, 0, 0, 0)
#define sendmsg(s, m, f) K(28, s, m, f, 0, 0, 0)
#define shutdown(s, h) (int)K(134, s, h, 0, 0, 0, 0)
#define socket(d, t, p) (int)K(97, d, t, p, 0, 0, 0)
#define socketpair(d, t, p, v) (int)K(135, d, t, p, v, 0, 0)
#define sync() (void)K(36, 0, 0, 0, 0, 0, 0)
#define truncate(p, n) (int)K(479, p, n, 0, 0, 0, 0)

static int say_returns;
/* What the runner keeps for each thread of the program, reached through the GS base (which
 * Linux x86-64 programs do not use): the registers a stub saves, the runner's own stack for
 * this thread, both thread pointers, the signal mask, the vector registers across a call.
 * The first 0x140 bytes have the layout of the saved registers in a signal context (R_*). */
struct thread {
    uint64_t context[40];       /* 0x000 */
    uint64_t site;              /* 0x140: which rewritten system call a stub came from */
    uint8_t *stack_top;         /* 0x148 */
    struct thread *self;        /* 0x150 */
    uint64_t host, guest;       /* 0x158, 0x160: the runner's thread pointer, the program's */
    uint64_t mask;              /* 0x168: the program's signal mask, Linux numbering, bit n-1 */
    int own_stack, tid;         /* 0x170: on the runner's stack (came by a stub), not the program's (came by a trap) */
    uint64_t clear_tid;         /* 0x178: where to write 0 and wake when this thread ends */
    long ended;                 /* 0x180 */
    uint8_t unused[0x200 - 0x188];
    uint8_t vectors[512];       /* 0x200 */
    uint64_t set_parent, set_child; /* where a new thread's number is to be written */
    uint64_t alt_stack, alt_size;   /* the stack this thread asked to have its signal handlers run on (sigaltstack) */
    uint64_t guest_rsp;             /* the program's stack pointer at the system call being answered */
    volatile int started;
    int host_tid;                   /* the PS5's number for this thread (the first one's `tid` is the process's) */
} __attribute__((aligned(64)));
_Static_assert(__builtin_offsetof(struct thread, site) == 0x140 && __builtin_offsetof(struct thread, stack_top) == 0x148 &&
               __builtin_offsetof(struct thread, self) == 0x150 && __builtin_offsetof(struct thread, vectors) == 0x200, "the stubs' assembly uses these offsets");
static struct thread first_thread;
static inline struct thread *me(void) { struct thread *thread; __asm__("mov %%gs:0x150, %0" : "=r"(thread)); return thread; }
static void set_gs(struct thread *thread) { uint64_t value = (uint64_t)thread; thread->self = thread; sys3(165, 131, &value, 0); } /* AMD64_SET_GSBASE */
/* With more than one thread, the runner's own tables (descriptors, memory, code) are changed
 * by one thread at a time. Calls that may wait (read, sleep, wait for a child...) do not
 * take this. */
static volatile int tables_busy;
static volatile int thread_count = 1;
static int threads_started;
static void lock_tables(void) { if (threads_started) while (__sync_lock_test_and_set(&tables_busy, 1)) sys3(331, 0, 0, 0); /* sched_yield */ }
static void unlock_tables(void) { if (threads_started) __sync_lock_release(&tables_busy); }
#define host_fs (me()->host)
#define guest_fs (me()->guest)
#define blocked (me()->mask)
#define fpu_state (me()->vectors)
#define on_own_stack (me()->own_stack)

static int exit_log = -1; /* see lx_exit */
static int say_fd = 2; /* with -t: a copy of where errors went at the start, so that a program redirecting its own does not hide the trace */
static void say(const char *format, ...)
{
    char line[400];
    va_list list;
    va_start(list, format);
    int size = vsnprintf(line, sizeof line, format, list);
    va_end(list);
    if (size > (int)sizeof line - 2) size = (int)sizeof line - 2;
    if (size > 0 && line[size - 1] == '\n' && say_returns) { line[size - 1] = '\r'; line[size++] = '\n'; } /* the terminal is not adding them */
    if (size > 0) write(say_fd, line, (size_t)size);
}

/* FreeBSD errno -> Linux errno (they agree up to 34). */
static long lx_errno(int e)
{
    switch (e) {
    case EAGAIN: return 11; case EDEADLK: return 35; case ENAMETOOLONG: return 36; case ENOLCK: return 37;
    case ENOSYS: return 38; case ENOTEMPTY: return 39; case ELOOP: return 40; case ENOTSOCK: return 88;
    case EDESTADDRREQ: return 89; case EMSGSIZE: return 90; case EPROTOTYPE: return 91; case ENOPROTOOPT: return 92;
    case EPROTONOSUPPORT: return 93; case EOPNOTSUPP: return 95; case EAFNOSUPPORT: return 97;
    case EADDRINUSE: return 98; case EADDRNOTAVAIL: return 99; case ENETDOWN: return 100; case ENETUNREACH: return 101;
    case ECONNABORTED: return 103; case ECONNRESET: return 104; case ENOBUFS: return 105; case EISCONN: return 106;
    case ENOTCONN: return 107; case ETIMEDOUT: return 110; case ECONNREFUSED: return 111; case EHOSTUNREACH: return 113;
    case EALREADY: return 114; case EINPROGRESS: return 115; case ESTALE: return 116; case EOVERFLOW: return 75;
    case EILSEQ: return 84;
    default: return e <= 34 ? e : 5; /* EIO for the rest */
    }
}
static long result(long value) { return value < 0 ? -lx_errno(errno) : value; }
static long raw(long value) { return value < 0 ? -lx_errno((int)-value) : value; }

/* ---- paths ------------------------------------------------------------------------------ */

/* With a root folder, the program's "/" is that folder, "/ps5" is the PS5's own "/", and
 * "/dev/NAME" is the PS5's. Without one, paths are the PS5's as given. */
static void to_host(const char *guest, char *host)
{
    if (!strncmp(guest, "/ps5", 4) && (guest[4] == 0 || guest[4] == '/')) snprintf(host, PATHN, "%s", guest[4] ? guest + 4 : "/");
    else if (!strncmp(guest, "/dev/", 5)) snprintf(host, PATHN, "%s", guest);
    else snprintf(host, PATHN, "%s%s", root, guest);
}
static void to_guest(const char *host, char *guest)
{
    if (!strncmp(host, root, root_len) && (host[root_len] == 0 || host[root_len] == '/'))
        snprintf(guest, PATHN, "%s", host[root_len] ? host + root_len : "/");
    else snprintf(guest, PATHN, "/ps5%s", strcmp(host, "/") ? host : "");
}
/* The PS5's /data takes neither symbolic nor hard links. Under a root folder a symbolic link
 * is kept as a small file holding the target, told apart by a permission pattern nothing
 * else uses (r-----x-w-); the program is shown a link. A hard link becomes a copy. */
#define LINK_MODE 0412
#define SOCKET_MODE 0414
static int socket_shaped(const struct stat *st) { return S_ISREG(st->st_mode) && (st->st_mode & 07777) == SOCKET_MODE; }
static int link_shaped(const struct stat *st) { return S_ISREG(st->st_mode) && (st->st_mode & 07777) == LINK_MODE && st->st_size > 0 && st->st_size < PATHN; }
static ssize_t link_read(const char *host, char *out, size_t capacity)
{
    struct stat st;
    if (lstat(host, &st) != 0) return -1;
    if (S_ISLNK(st.st_mode)) { ssize_t got = readlink(host, out, capacity - 1); if (got > 0) out[got] = 0; return got > 0 ? got : -1; }
    if (!link_shaped(&st) || (size_t)st.st_size >= capacity) return -1;
    int fd = open(host, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t got = read(fd, out, capacity - 1);
    close(fd);
    if (got <= 0) return -1;
    out[got] = 0;
    return got;
}
static long link_make(const char *target, const char *host)
{
    size_t size = strlen(target);
    if (!size || size >= PATHN) return -36;
    int fd = open(host, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -lx_errno(errno);
    ssize_t put = write(fd, target, size);
    int failed = put != (ssize_t)size || fchmod(fd, LINK_MODE) != 0;
    close(fd);
    if (failed) { unlink(host); return -5; }
    return 0;
}
static long copy_file(const char *from, const char *to)
{
    struct stat st;
    if (lstat(from, &st) != 0) return -lx_errno(errno);
    if (!S_ISREG(st.st_mode)) return -1;
    int in = open(from, O_RDONLY);
    if (in < 0) return -lx_errno(errno);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (out < 0) { long r = -lx_errno(errno); close(in); return r; }
    static char block[65536];
    long r = 0;
    for (;;) {
        ssize_t got = read(in, block, sizeof block);
        if (got < 0) { r = -lx_errno(errno); break; }
        if (got == 0) break;
        if (write(out, block, (size_t)got) != got) { r = -lx_errno(errno); break; }
    }
    if (!r && fchmod(out, st.st_mode & 0777) != 0) r = -lx_errno(errno);
    close(in); close(out);
    if (r) unlink(to);
    return r;
}

static void drop_last(char *path)
{
    char *slash = strrchr(path, '/');
    if (slash) *slash = 0;
}
/* A path as the program gave it -> the PS5 path to use. Links are followed here, one name at
 * a time, because a link's target is a path in the program's view ("/bin/busybox"), which
 * the PS5's kernel would look up in its own. `seen`, if given, gets the path as the program
 * sees it (for chdir). Returns 0 or a negative Linux error. */
static long resolve(const char *path, char *host, int follow_last, char *seen)
{
    if (!path) return -14;
    if (!root_len) { if (strlen(path) >= PATHN) return -36; strcpy(host, path); return 0; }
    if (!path[0]) return -2;
    char work[PATHN], done[PATHN], link[PATHN], rest[PATHN];
    if (strlen(path) >= PATHN) return -36;
    strcpy(work, path);
    if (path[0] == '/') done[0] = 0; else strcpy(done, strcmp(gcwd, "/") ? gcwd : "");
    char *p = work;
    for (int links = 0;;) {
        while (*p == '/') p++;
        if (!*p) break;
        char *name = p;
        while (*p && *p != '/') p++;
        size_t length = (size_t)(p - name);
        int more = *p != 0; /* a "/" follows: this name must be a folder (or a link to one) */
        if (length == 1 && name[0] == '.') continue;
        if (length == 2 && name[0] == '.' && name[1] == '.') { drop_last(done); continue; }
        size_t have = strlen(done);
        if (have + 1 + length >= PATHN - root_len - 1) return -36;
        done[have] = '/'; memcpy(done + have + 1, name, length); done[have + 1 + length] = 0;
        if (more || follow_last) {
            to_host(done, host);
            ssize_t got = link_read(host, link, sizeof link);
            if (got > 0) {
                if (++links > 40) return -40;
                if (snprintf(rest, sizeof rest, "%s%s", link, p) >= (int)sizeof rest) return -36;
                if (link[0] == '/') done[0] = 0; else drop_last(done);
                strcpy(work, rest); p = work;
            }
        }
    }
    if (!done[0]) strcpy(done, "/");
    to_host(done, host);
    if (seen) strcpy(seen, done);
    return 0;
}
/* Under a root folder, the path each descriptor was opened by (as the program sees it), for
 * the calls that name a file relative to an open folder. */
static void fd_path_set(int fd, const char *seen)
{
    if (fd < 0 || fd >= 1024) return;
    free(fd_paths[fd]);
    fd_paths[fd] = seen ? strdup(seen) : NULL;
}
/* For the calls that take a folder descriptor and a path: which descriptor and path to hand
 * the PS5. A path from "/", from the working folder or from a folder whose own path is known
 * is resolved as above; otherwise it is passed as it is. */
static long at_path(int dirfd, const char *path, char *host, int follow_last, int *use_fd)
{
    if (!path) return -14;
    if (path[0] == '/' || dirfd == -100) { *use_fd = AT_FDCWD; return resolve(path, host, follow_last, NULL); }
    if (root_len && dirfd >= 0 && dirfd < 1024 && fd_paths[dirfd]) {
        char whole[PATHN];
        if (snprintf(whole, sizeof whole, "%s/%s", fd_paths[dirfd], path) >= (int)sizeof whole) return -36;
        *use_fd = AT_FDCWD;
        return resolve(whole, host, follow_last, NULL);
    }
    if (strlen(path) >= PATHN) return -36;
    strcpy(host, path); *use_fd = dirfd;
    return 0;
}

/* ---- memory the program has --------------------------------------------------------------- */

/* Every piece of memory handed to the program, so that exec can give it all back, and so
 * that a signal can tell whether it interrupted the program or this runner. */
struct span { uint64_t start, size, asked; }; /* asked: the length the program asked for, which may be less than it got */
static struct span spans[4096]; static int nspans;
static struct pool *pool_of(uint64_t address);
static int in_program(uint64_t address)
{
    if (pool_of(address)) return 1;
    for (int i = 0; i < nspans; i++) if (address - spans[i].start < spans[i].size) return 1;
    return 0;
}
static void span_add(uint64_t start, uint64_t size)
{
    for (int i = 0; i < nspans; i++) if (start >= spans[i].start && start + size <= spans[i].start + spans[i].size) return;
    if (nspans < (int)(sizeof spans / sizeof *spans)) spans[nspans++] = (struct span){start, size, size};
}
static void span_asked(uint64_t start, uint64_t asked)
{
    for (int i = 0; i < nspans; i++) if (spans[i].start == start) spans[i].asked = asked;
}
/* Take [start, start+size) out of the record: a piece given back may be the middle of one. */
static void span_remove(uint64_t start, uint64_t size)
{
    uint64_t end = start + size;
    for (int i = 0; i < nspans; i++) {
        uint64_t s0 = spans[i].start, s1 = s0 + spans[i].size;
        if (s1 <= start || s0 >= end) continue;
        if (s0 >= start && s1 <= end) { spans[i--] = spans[--nspans]; continue; }
        if (s0 < start && s1 > end) { /* cut out of the middle: two pieces */
            spans[i].size = start - s0;
            if (nspans < (int)(sizeof spans / sizeof *spans)) spans[nspans++] = (struct span){end, s1 - end, s1 - end};
            continue;
        }
        if (s0 < start) spans[i].size = start - s0;
        else { spans[i].start = end; spans[i].size = s1 - end; }
    }
}

/* Memory for code. Measured on firmware 13.60: the first process may map memory that is
 * writable and executable, as much as it likes; a process forked from it may not (neither at
 * once nor by changing plain memory afterwards), but it can write to and run what it
 * inherited. So all code memory is reserved once, before the first fork, and every program
 * in every descendant is loaded into its own copy of that reservation. A low part sits
 * where fixed-address programs expect to be. Pages handed back are cleared when reused. */
struct pool { uint8_t *base; size_t pages; uint8_t *used, *stale, *stubs, *stubs_end, *stubs_next; };
static struct pool pools[2];
static struct pool *pool_of(uint64_t address)
{
    for (int i = 0; i < 2; i++) if (pools[i].base && address - (uint64_t)pools[i].base < pools[i].pages * HOST_PAGE) return &pools[i];
    return NULL;
}
static int bit_get(const uint8_t *bits, size_t i) { return bits[i >> 3] >> (i & 7) & 1; }
static void bit_put(uint8_t *bits, size_t i, int on) { if (on) bits[i >> 3] |= (uint8_t)(1u << (i & 7)); else bits[i >> 3] &= (uint8_t)~(1u << (i & 7)); }
static void pool_take(struct pool *pool, size_t first, size_t count)
{
    for (size_t i = first; i < first + count; i++) {
        if (bit_get(pool->stale, i)) { memset(pool->base + i * HOST_PAGE, 0, HOST_PAGE); bit_put(pool->stale, i, 0); }
        bit_put(pool->used, i, 1);
    }
}
static void pool_give(struct pool *pool, size_t first, size_t count)
{
    for (size_t i = first; i < first + count; i++) if (bit_get(pool->used, i)) { bit_put(pool->used, i, 0); bit_put(pool->stale, i, 1); }
}
static uint8_t *pool_alloc(size_t size)
{
    size_t count = (size + HOST_PAGE - 1) / HOST_PAGE;
    struct pool *pool = &pools[0];
    if (!pool->base || !count || count > pool->pages) return NULL;
    for (size_t first = 0, run = 0, i = 0; i < pool->pages; i++) {
        if (bit_get(pool->used, i)) { run = 0; first = i + 1; continue; }
        if (++run == count) { pool_take(pool, first, count); return pool->base + first * HOST_PAGE; }
    }
    return NULL;
}
/* How much to keep for programs' code. Every process started from this one gets its own copy
 * of the reservation, and the PS5 counts all of them against one budget whether used or not:
 * with 1024 MB, a package manager with a dozen helpers running ran out; with 512 it did not.
 * (MAP_NORESERVE changes nothing.) -m MB sets it, for a program with more code than this. */
static size_t pool_limit = 256;
static void pool_start(void)
{
    static const size_t sizes[] = {1024, 512, 256, 128, 64};
    for (unsigned i = 0; i < 5 && !pools[0].base; i++) {
        if (sizes[i] > pool_limit) continue;
        uint8_t *base = mmap(NULL, sizes[i] << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (base != MAP_FAILED) { pools[0].base = base; pools[0].pages = (sizes[i] << 20) / HOST_PAGE; }
    }
    /* fixed-address programs: linkers put them at 0x200000 (lld) or 0x400000 (GNU ld) */
    uint8_t *low = mmap((void *)0x200000, 64ul << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE | MAP_FIXED | MAP_EXCL, -1, 0);
    if (low != MAP_FAILED) { pools[1].base = low; pools[1].pages = (64ul << 20) / HOST_PAGE; }
    void *shared = mmap(NULL, SEEN_ROOM, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    if (shared != MAP_FAILED) seen = shared;
    for (int i = 0; i < 2; i++) {
        if (!pools[i].base) continue;
        /* the last sixteenth holds the stubs that system calls jump to (near enough for a 32-bit jump) */
        pools[i].stubs_end = pools[i].base + pools[i].pages * HOST_PAGE;
        pools[i].pages -= pools[i].pages / 16;
        pools[i].stubs = pools[i].stubs_next = pools[i].base + pools[i].pages * HOST_PAGE;
        pools[i].used = calloc(1, pools[i].pages / 8 + 1); pools[i].stale = calloc(1, pools[i].pages / 8 + 1);
        if (!pools[i].used || !pools[i].stale) pools[i].base = NULL;
    }
}

/* Code with system calls in it: one bit per byte says "a syscall instruction was here". */
struct region { uint8_t *start; size_t size; uint8_t *bits; };
static struct region regions[2048]; static int nregions;
static void region_remove(uint8_t *start, size_t size)
{
    for (int i = 0; i < nregions; i++)
        if (regions[i].start >= start && regions[i].start + regions[i].size <= start + size) {
            free(regions[i].bits);
            regions[i--] = regions[--nregions];
        }
}
/* Where each rewritten system call continues afterwards, and where to send the program to
 * make the call once more (after a signal handler, or for a call that is to be restarted). */
static uint64_t *site_tail, *site_again;
static unsigned nsites, sites_room;
static unsigned long sites_jumped, sites_trapped;
void thunk_entry(void);
static int site_add(uint64_t again)
{
    if (nsites == sites_room) {
        unsigned room = sites_room ? sites_room * 2 : 1024;
        uint64_t *tails = malloc(sizeof *tails * room), *agains = malloc(sizeof *agains * room);
        if (!tails || !agains) { free(tails); free(agains); return -1; }
        if (nsites) { memcpy(tails, site_tail, sizeof *tails * nsites); memcpy(agains, site_again, sizeof *agains * nsites); }
        if (!threads_started) { free(site_tail); free(site_again); } /* another thread may be reading the old ones */
        site_tail = tails; site_again = agains; sites_room = room;
    }
    site_again[nsites] = again; site_tail[nsites] = 0;
    return (int)nsites++;
}
/* Copy whole instructions to another place, correcting operands that are relative to the
 * instruction's own address. Returns 0 if one cannot be corrected. */
static unsigned move_code(uint8_t *to, const uint8_t *from, unsigned size)
{
    for (unsigned at = 0; at < size;) {
        struct x86_insn in = x86_decode(from + at, size - at);
        memcpy(to + at, from + at, in.length);
        if (in.rip_disp) {
            int32_t disp;
            memcpy(&disp, from + at + in.rip_disp, 4);
            int64_t moved = (int64_t)disp + ((int64_t)(uintptr_t)from - (int64_t)(uintptr_t)to);
            if (moved != (int32_t)moved) return 0;
            disp = (int32_t)moved;
            memcpy(to + at + in.rip_disp, &disp, 4);
        }
        at += in.length;
    }
    return size;
}
/* A stub for one system call: the instructions moved from before it; the program's rax put
 * away, the call's number in the table in its place, and a jump into the runner; then the
 * instructions moved from after it and a jump back. */
static uint8_t *make_stub(const uint8_t *site, const uint8_t *before, unsigned before_len, const uint8_t *after, unsigned after_len,
                          int ends_in_return, const uint8_t *back)
{
    struct pool *pool = NULL;
    for (int i = 0; i < 2; i++) if (pools[i].base && site >= pools[i].base && site < pools[i].stubs) pool = &pools[i];
    if (!pool || pool->stubs_end - pool->stubs_next < 128) return NULL;
    uint8_t *stub = pool->stubs_next, *p = stub;
    if (before_len && !move_code(p, before, before_len)) return NULL;
    p += before_len;
    int id = site_add((uint64_t)p);
    if (id < 0) return NULL;
    /* Nothing is put on the program's stack: a thread that is ending has already given its stack back. */
    static const uint8_t keep_rax[] = {0x65, 0x48, 0x89, 0x04, 0x25, 0x78, 0x00, 0x00, 0x00, 0xb8}; /* mov %rax,%gs:0x78; mov $imm32,%eax */
    memcpy(p, keep_rax, sizeof keep_rax); p += sizeof keep_rax;
    memcpy(p, &id, 4); p += 4;
    static const uint8_t jump_far[] = {0xff, 0x25, 0, 0, 0, 0}; /* jmp *0(%rip) */
    uint64_t entry = (uint64_t)thunk_entry;
    memcpy(p, jump_far, sizeof jump_far); p += sizeof jump_far;
    memcpy(p, &entry, 8); p += 8;
    site_tail[id] = (uint64_t)p;
    if (after_len && !move_code(p, after, after_len)) { nsites--; return NULL; }
    p += after_len;
    if (!ends_in_return) { int32_t rel = (int32_t)(back - (p + 5)); *p++ = 0xe9; memcpy(p, &rel, 4); p += 4; }
    pool->stubs_next = (uint8_t *)(((uintptr_t)p + 7) & ~(uintptr_t)7);
    return stub;
}
static void jump_to(uint8_t *from, const uint8_t *to, const uint8_t *fill_end)
{
    int32_t rel = (int32_t)(to - (from + 5));
    from[0] = 0xe9; memcpy(from + 1, &rel, 4);
    for (uint8_t *p = from + 5; p < fill_end; p++) *p = 0xcc;
}
static int is_filler(const uint8_t *p, size_t left, unsigned *length)
{
    struct x86_insn in = x86_decode(p, left);
    unsigned at = 0;
    while (at < in.length && (p[at] == 0x66 || p[at] == 0x2e)) at++;
    *length = in.length;
    return p[0] == 0xcc || p[at] == 0x90 || (at + 1 < in.length && p[at] == 0x0f && p[at + 1] == 0x1f);
}
/* Go through code that is writable now and about to run, one instruction at a time, and deal
 * with each `syscall`: where a few neighbouring instructions can be moved, the call becomes
 * a jump to a stub (no trap, so no kernel involved in getting to the runner); otherwise it
 * becomes an illegal instruction and the trap handler takes it. `start` must be the start of
 * an instruction. */
/* What going through a file's code found is kept for every process started from this one (in
 * memory they share), so that a program started again, by any of them, is not gone through
 * again: its system calls are rewritten from the list. A file is known by its place on disk,
 * size and time, and the piece of it that was placed. */
struct seen_site { uint32_t at, end; uint8_t kind, before, after, returns; }; /* kind: 0 trap only, 1 moved from before (trap kept), 2 moved from after, 3 moved from before with the call's own bytes */
struct seen_file { uint64_t device, number, size, time, changed, offset, length; uint32_t count, bytes; };
static struct seen_site *noting; /* while a file is gone through: what is found */
static unsigned noted, noting_room;
static uint8_t *noting_base;
static void note_site(const uint8_t *at, const uint8_t *end, int kind, unsigned before, unsigned after, int returns)
{
    if (!noting) return;
    if (noted >= noting_room) { noting = NULL; return; } /* too many: not kept */
    noting[noted++] = (struct seen_site){(uint32_t)(at - noting_base), (uint32_t)(end - noting_base), (uint8_t)kind, (uint8_t)before, (uint8_t)after, (uint8_t)returns};
}
static const struct seen_file *seen_find(const struct seen_file *key)
{
    if (!seen) return NULL;
    uint32_t used = seen->used;
    for (uint32_t at = 16; at + sizeof *key <= used;) {
        const struct seen_file *file = (const void *)((const uint8_t *)seen + at);
        if (!file->bytes || at + file->bytes > used) break;
        if (!memcmp(file, key, 56)) return file;
        at += file->bytes;
    }
    return NULL;
}
static void seen_keep(const struct seen_file *key, const struct seen_site *sites, unsigned count)
{
    uint32_t bytes = (uint32_t)(sizeof *key + sizeof *sites * count + 7) & ~7u;
    if (!seen) return;
    for (int tries = 0; __sync_lock_test_and_set(&seen->busy, 1); tries++) if (tries > 100000) return; /* another process is adding one */
    uint32_t used = seen->used < 16 ? 16 : seen->used;
    if (used + bytes <= SEEN_ROOM && !seen_find(key)) {
        struct seen_file *file = (void *)((uint8_t *)seen + used);
        *file = *key; file->count = count; file->bytes = bytes;
        memcpy(file + 1, sites, sizeof *sites * count);
        seen->used = used + bytes; /* published last: readers never see half of one */
    }
    __sync_lock_release(&seen->busy);
}

/* Where a jump or call inside the code lands, if it says so itself (relative ones do). */
static long branch_target(const uint8_t *p, const struct x86_insn *in, size_t at)
{
    unsigned skip = 0;
    while (skip < in->length && (p[skip] == 0x66 || p[skip] == 0x67 || p[skip] == 0xf2 || p[skip] == 0xf3 || p[skip] == 0x2e || p[skip] == 0x3e || (p[skip] & 0xf0) == 0x40)) skip++;
    if (skip >= in->length) return -1;
    unsigned op = p[skip];
    if ((op >= 0x70 && op <= 0x7f) || op == 0xeb || (op >= 0xe0 && op <= 0xe3)) return (long)(at + in->length) + (int8_t)p[in->length - 1];
    if (op == 0xe8 || op == 0xe9 || (op == 0x0f && skip + 1 < in->length && p[skip + 1] >= 0x80 && p[skip + 1] <= 0x8f)) {
        int32_t rel;
        memcpy(&rel, p + in->length - 4, 4);
        return (long)(at + in->length) + rel;
    }
    return -1;
}
static int lands_inside(const uint8_t *targets, size_t from, size_t to) /* a target after `from`, before `to` */
{
    for (size_t k = from + 1; targets && k < to; k++) if (targets[k >> 3] >> (k & 7) & 1) return 1;
    return 0;
}
static unsigned patch(uint8_t *start, size_t size)
{
    unsigned sites = 0, lengths[8];
    int have = 0;
    uint8_t *bits = NULL, *targets = calloc(1, size / 8 + 1);
    region_remove(start, size);
    for (size_t k = 0; targets && k < size;) { /* first: where jumps land, so that nothing jumped into is moved */
        struct x86_insn in = x86_decode(start + k, size - k);
        long target = in.flags & X86_BRANCH ? branch_target(start + k, &in, k) : -1;
        if (target >= 0 && (size_t)target < size) targets[target >> 3] |= (uint8_t)(1u << (target & 7));
        k += in.length;
    }
    for (size_t k = 0; k < size;) {
        struct x86_insn in = x86_decode(start + k, size - k);
        if (!(in.flags & X86_SYSCALL)) {
            if (in.flags & (X86_BAD | X86_BRANCH)) have = 0;
            else { if (have == 8) { memmove(lengths, lengths + 1, 7 * sizeof *lengths); have = 7; } lengths[have++] = in.length; }
            k += in.length;
            continue;
        }
        uint8_t *at = start + k, *stub = NULL;
        unsigned before = 0;
        int trap_kept = 0;
        sites++;
        /* 1: the one instruction before it, if that is five bytes or more (most are: "mov $number, %eax") */
        if (have && lengths[have - 1] >= 5 && !lands_inside(targets, k - lengths[have - 1], k)) before = lengths[have - 1];
        if (before && (stub = make_stub(at - before, at - before, before, NULL, 0, 0, at + 2)) != NULL) trap_kept = 1;
        /* 2: the call and what follows it, up to five bytes */
        if (!stub) {
            size_t q = k + 2;
            unsigned total = 2, after = 0, length;
            int returns = 0, ok = 1;
            for (int n = 0; total < 5 && n < 3 && q < size; n++) {
                struct x86_insn next = x86_decode(start + q, size - q);
                if (next.flags & X86_RET) { returns = 1; after += next.length; total += next.length; q += next.length; break; }
                if (next.flags & (X86_BAD | X86_BRANCH | X86_SYSCALL)) { ok = 0; break; }
                after += next.length; total += next.length; q += next.length;
            }
            while (ok && returns && total < 5 && q < size && is_filler(start + q, size - q, &length)) { total += length; q += length; }
            if (ok && total >= 5 && !lands_inside(targets, k, q) && (stub = make_stub(at, NULL, 0, at + 2, after, returns, start + q)) != NULL) {
                note_site(at, start + q, 2, 0, after, returns);
                jump_to(at, stub, start + q);
                sites_jumped++; have = 0; k = q;
                continue;
            }
        }
        /* 3: several instructions before it */
        if (!stub) {
            int n = have;
            before = 0;
            while (n > 0 && before < 5 && have - n < 4) before += lengths[--n];
            if (before >= 5 && !lands_inside(targets, k - before, k) && (stub = make_stub(at - before, at - before, before, NULL, 0, 0, at + 2)) != NULL) trap_kept = 1;
        }
        /* 4: three or four bytes of instructions before it, and the call's own two bytes (no trap is kept) */
        if (!stub) {
            int n = have;
            before = 0;
            while (n > 0 && before < 3 && have - n < 4) before += lengths[--n];
            if (before >= 3 && !lands_inside(targets, k - before, k + 2) && (stub = make_stub(at - before, at - before, before, NULL, 0, 0, at + 2)) != NULL) {
                note_site(at, at + 2, 3, before, 0, 0);
                jump_to(at - before, stub, at + 2);
                sites_jumped++; have = 0; k += 2;
                continue;
            }
        }
        if (stub) { note_site(at, at + 2, 1, before, 0, 0); jump_to(at - before, stub, at); sites_jumped++; }
        else { note_site(at, at + 2, 0, 0, 0, 0); sites_trapped++; }
        /* the call itself traps: for a jump straight to it, and when nothing could be moved */
        (void)trap_kept;
        if (!bits) bits = calloc(1, size / 8 + 1);
        at[1] = 0x0b;
        if (bits) bits[k >> 3] |= (uint8_t)(1u << (k & 7));
        have = 0; k += 2;
    }
    free(targets);
    if (bits) {
        if (nregions < (int)(sizeof regions / sizeof *regions)) regions[nregions++] = (struct region){start, size, bits};
        else free(bits);
    }
    return sites;
}
/* Rewrite a piece of code from a list made earlier. Returns 0 if the code is not what the list
 * was made from (then nothing was changed). */
static int patch_from(uint8_t *memory, size_t size, const struct seen_site *sites, unsigned count)
{
    uint8_t *bits = NULL;
    for (unsigned i = 0; i < count; i++) {
        const struct seen_site *site = &sites[i];
        if ((size_t)site->at + 2 > size || site->end > size || site->before > site->at || memory[site->at] != 0x0f || memory[site->at + 1] != 0x05) return 0;
    }
    region_remove(memory, size);
    for (unsigned i = 0; i < count; i++) {
        const struct seen_site *site = &sites[i];
        uint8_t *at = memory + site->at, *stub = NULL;
        if (site->kind == 2 && (stub = make_stub(at, NULL, 0, at + 2, site->after, site->returns, memory + site->end)) != NULL) {
            jump_to(at, stub, memory + site->end);
            sites_jumped++;
            continue;
        }
        if (site->kind == 3 && (stub = make_stub(at - site->before, at - site->before, site->before, NULL, 0, 0, at + 2)) != NULL) {
            jump_to(at - site->before, stub, at + 2);
            sites_jumped++;
            continue;
        }
        if (site->kind == 1 && (stub = make_stub(at - site->before, at - site->before, site->before, NULL, 0, 0, at + 2)) != NULL) jump_to(at - site->before, stub, at);
        if (stub) sites_jumped++; else sites_trapped++;
        if (!bits) bits = calloc(1, size / 8 + 1);
        at[1] = 0x0b;
        if (bits) bits[site->at >> 3] |= (uint8_t)(1u << (site->at & 7));
    }
    if (bits) {
        if (nregions < (int)(sizeof regions / sizeof *regions)) regions[nregions++] = (struct region){memory, size, bits};
        else free(bits);
    }
    return 1;
}
/* The same for a piece of a program or library file placed at `memory`: only its sections
 * of code are gone through, each from its own start. Other executable-looking parts (the
 * file's headers, tables of constants) are left alone. */
/* Which file each piece of code in memory came from, for a crash report (see on_fault). */
static struct module { uint64_t start, size, offset; char name[72]; } modules[96];
static int nmodules;
static const char *placing; /* the file being placed now, when it was not opened by the program itself */
static void module_note(const uint8_t *memory, size_t size, int fd, uint64_t offset)
{
    const char *path = placing ? placing : fd >= 0 && fd < 1024 && fd_paths[fd] ? fd_paths[fd] : exe_path;
    struct module *m = NULL;
    for (int i = 0; i < nmodules && !m; i++) if (modules[i].start == (uint64_t)memory) m = &modules[i]; /* placed again at the same address */
    if (!m && nmodules < (int)(sizeof modules / sizeof *modules)) m = &modules[nmodules++];
    if (!m) return;
    size_t length = strlen(path);
    m->start = (uint64_t)memory; m->size = size; m->offset = offset;
    snprintf(m->name, sizeof m->name, "%s%s", length >= sizeof m->name ? "..." : "", length >= sizeof m->name ? path + length - (sizeof m->name - 4) : path);
}
static unsigned patch_file(uint8_t *memory, size_t size, int fd, uint64_t offset)
{
    module_note(memory, size, fd, offset);
    struct { uint8_t ident[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } head;
    struct section { uint32_t name, type; uint64_t flags, address, offset, size; uint32_t link, info; uint64_t align, entry_size; } *sections = NULL;
    static struct seen_site found[32768];
    struct seen_file key;
    struct stat st;
    unsigned sites = 0;
    int keyed = seen && fstat(fd, &st) == 0;
    if (keyed) {
        memset(&key, 0, sizeof key);
        key.device = (uint64_t)st.st_dev; key.number = (uint64_t)st.st_ino; key.size = (uint64_t)st.st_size;
        key.time = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec; key.changed = (uint64_t)st.st_ctim.tv_sec * 1000000000ull + (uint64_t)st.st_ctim.tv_nsec;
        key.offset = offset; key.length = size;
        const struct seen_file *known = seen_find(&key);
        if (known && patch_from(memory, size, (const struct seen_site *)(known + 1), known->count)) return known->count;
        noting = found; noted = 0; noting_room = sizeof found / sizeof *found; noting_base = memory;
    }
    if (pread(fd, &head, sizeof head, 0) != sizeof head || memcmp(head.ident, "\177ELF\2\1", 6) != 0 || head.shentsize != sizeof *sections ||
        !head.shnum || head.shnum > 1024 || !(sections = malloc(sizeof *sections * head.shnum)) ||
        pread(fd, sections, sizeof *sections * head.shnum, (off_t)head.shoff) != (ssize_t)(sizeof *sections * head.shnum)) {
        free(sections);
        sites = patch(memory, size); /* no list of sections: the whole piece, from its start */
    } else {
        for (unsigned i = 0; i < head.shnum; i++) {
            struct section *section = &sections[i];
            if (section->type != 1 || !(section->flags & 4) || !section->size) continue;
            uint64_t from = section->offset > offset ? section->offset : offset;
            uint64_t to = section->offset + section->size < offset + size ? section->offset + section->size : offset + size;
            if (to > from) sites += patch(memory + (from - offset), to - from);
        }
        free(sections);
    }
    if (keyed && noting) seen_keep(&key, found, noted);
    noting = NULL;
    return sites;
}

static int was_syscall(const uint8_t *at)
{
    for (int i = 0; i < nregions; i++) {
        size_t offset = (size_t)(at - regions[i].start);
        if (at >= regions[i].start && offset < regions[i].size) {
            if (regions[i].bits[offset >> 3] & (1u << (offset & 7))) return 1;
        }
    }
    return 0;
}

/* The PS5 maps memory in 16 KiB pages; Linux programs think in 4 KiB. A request that lines
 * up with the PS5's pages is passed on. One that does not (a 4 KiB guard page in the middle
 * of a heap, a file mapped at a 4 KiB offset) is answered inside memory that is already
 * there: guards and partial unmaps are skipped (they only catch bugs), partial mappings are
 * made usable and filled in. Files are always copied in, never shared. */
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
/* Whether a new mapping should come from the code memory: it is to be executable, or it is
 * the start of a program or library file (whose loader will next ask for executable parts
 * inside it, at fixed places). */
static int for_code(int prot, int fd, int64_t off)
{
    uint8_t magic[4];
    if (prot & PROT_EXEC) return 1;
    return fd >= 0 && off == 0 && pread(fd, magic, 4, 0) == 4 && !memcmp(magic, "\177ELF", 4);
}
static long lx_mmap(uint64_t addr, uint64_t len, int prot, int lx, int fd, int64_t off)
{
    if (!len) return -22;
    if (lx & 0x20) fd = -1; /* MAP_ANONYMOUS */
    prot &= 7;
    int filled = fd >= 0, code = filled && (prot & PROT_EXEC);
    struct pool *pool;
    if (!(lx & 0x10) && for_code(prot, fd, off)) {
        uint8_t *p = pool_alloc(len);
        if (p) {
            long r = filled ? fill(p, len, fd, off) : 0;
            if (r) { pool_give(pool_of((uint64_t)p), (size_t)(p - pool_of((uint64_t)p)->base) / HOST_PAGE, (len + HOST_PAGE - 1) / HOST_PAGE); return r; }
            if (code) patch_file(p, len, fd, (uint64_t)off);
            return (long)p;
        }
        if (!is_top && (prot & PROT_EXEC)) return -12; /* only the first process could map more */
    }
    if ((lx & 0x10) && !(addr & 0xfff) && (pool = pool_of(addr)) != NULL) { /* a fixed place inside code memory: always there, always usable */
        if (addr + len > (uint64_t)pool->base + pool->pages * HOST_PAGE) return -12;
        size_t first = (size_t)(page_down(addr) - (uint64_t)pool->base) / HOST_PAGE, count = (size_t)(page_up(addr + len) - page_down(addr)) / HOST_PAGE;
        pool_take(pool, first, count);
        long r = fill((uint8_t *)addr, len, fd, off);
        if (r) return r;
        if (code) patch_file((uint8_t *)addr, len, fd, (uint64_t)off);
        return (long)addr;
    }
    if (!(lx & 0x10)) { /* anywhere: whole PS5 pages, filled if it is a file */
        uint8_t *p = mmap(NULL, page_up(len), filled ? PROT_READ | PROT_WRITE : prot, MAP_ANON | (!filled && (lx & 1) ? MAP_SHARED : MAP_PRIVATE), -1, 0); /* shared with children, if asked */
        if (p == MAP_FAILED) return -lx_errno(errno);
        if (filled) {
            long r = fill(p, len, fd, off);
            if (r) { munmap(p, page_up(len)); return r; }
            if (code) patch_file(p, len, fd, (uint64_t)off);
            if (prot != (PROT_READ | PROT_WRITE)) mprotect(p, page_up(len), prot | PROT_READ);
        }
        span_add((uint64_t)p, page_up(len));
        span_asked((uint64_t)p, len);
        return (long)p;
    }
    if (addr & 0xfff) return -22;
    if (!(addr & (HOST_PAGE - 1))) { /* fixed, from a PS5 page line: the whole pages are replaced */
        uint64_t whole = page_down(len), tail = len - whole;
        if (whole) {
            region_remove((uint8_t *)addr, whole);
            uint8_t *p = mmap((void *)addr, whole, filled ? PROT_READ | PROT_WRITE : prot, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0);
            if (p == MAP_FAILED) return -lx_errno(errno);
            span_add(addr, whole);
            if (filled) {
                long r = fill(p, whole, fd, off);
                if (r) return r;
                if (code) patch_file(p, whole, fd, (uint64_t)off);
                if (prot != (PROT_READ | PROT_WRITE)) mprotect(p, whole, prot | PROT_READ);
            }
        }
        if (!tail) return (long)addr;
        addr += whole; len = tail; off += (int64_t)whole; /* the last part page: as below */
        if (!prot) return (long)(addr - whole);
        if (mprotect((void *)addr, HOST_PAGE, PROT_READ | PROT_WRITE | (prot & PROT_EXEC)) != 0) {
            if (mmap((void *)addr, HOST_PAGE, PROT_READ | PROT_WRITE | (prot & PROT_EXEC), MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0) == MAP_FAILED)
                return -lx_errno(errno);
            span_add(addr, HOST_PAGE);
        }
        long r = fill((uint8_t *)addr, len, fd, off);
        if (r) return r;
        if (code) patch_file((uint8_t *)addr, len, fd, (uint64_t)off);
        return (long)(addr - whole);
    }
    if (!prot) return (long)addr; /* a guard inside a PS5 page: skipped */
    /* fixed, inside PS5 pages: make them usable and fill the range */
    uint64_t first = page_down(addr), size = page_up(addr + len) - first;
    if (mprotect((void *)first, size, PROT_READ | PROT_WRITE | (prot & PROT_EXEC)) != 0) {
        /* part of it is not there yet: map what is missing, page by page */
        for (uint64_t page = first; page < first + size; page += HOST_PAGE)
            if (mprotect((void *)page, HOST_PAGE, PROT_READ | PROT_WRITE | (prot & PROT_EXEC)) != 0) {
                if (mmap((void *)page, HOST_PAGE, PROT_READ | PROT_WRITE | (prot & PROT_EXEC), MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0) == MAP_FAILED)
                    return -lx_errno(errno);
                span_add(page, HOST_PAGE);
            }
    }
    long r = fill((uint8_t *)addr, len, fd, off);
    if (r) return r;
    if (code) patch_file((uint8_t *)addr, len, fd, (uint64_t)off);
    return (long)addr;
}
static long lx_mprotect(uint64_t addr, uint64_t len, int prot)
{
    prot &= 7;
    if (pool_of(addr)) { /* code memory keeps every right; code not yet gone through is gone through now */
        int known = 0;
        for (int i = 0; i < nregions && !known; i++) known = (uint64_t)regions[i].start < addr + len && addr < (uint64_t)regions[i].start + regions[i].size;
        if ((prot & PROT_EXEC) && !known) patch((uint8_t *)addr, len);
        return 0;
    }
    if (prot & PROT_EXEC) { /* about to be code: it may hold system calls */
        if (mprotect((void *)page_down(addr), page_up(addr + len) - page_down(addr), PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return -lx_errno(errno);
        patch((uint8_t *)addr, len);
        return 0; /* left writable: another part of the same PS5 page may need it */
    }
    if (!(addr & (HOST_PAGE - 1)) && !(len & (HOST_PAGE - 1))) return result(mprotect((void *)addr, len, prot));
    if (!(prot & PROT_WRITE)) return 0; /* taking rights away from part of a PS5 page: skipped */
    return result(mprotect((void *)page_down(addr), page_up(addr + len) - page_down(addr), prot | PROT_READ | PROT_WRITE));
}
static long lx_munmap(uint64_t addr, uint64_t len)
{
    uint64_t first = page_up(addr), last = page_down(addr + len); /* only the whole PS5 pages inside */
    struct pool *pool = pool_of(addr);
    /* ...and the last part page too when it is the end of what was handed out (a 4 KiB request got 16 KiB) */
    for (int i = 0; i < nspans; i++)
        if (addr >= spans[i].start && addr < spans[i].start + spans[i].size && addr + len >= spans[i].start + spans[i].asked && page_up(addr + len) == spans[i].start + spans[i].size)
            last = page_up(addr + len);
    if (pool) {
        if (last > first) { region_remove((uint8_t *)first, last - first); pool_give(pool, (size_t)(first - (uint64_t)pool->base) / HOST_PAGE, (size_t)(last - first) / HOST_PAGE); }
        return 0;
    }
    if (last > first) {
        region_remove((uint8_t *)first, last - first);
        span_remove(first, last - first);
        munmap((void *)first, last - first);
    }
    return 0;
}

/* ---- files ------------------------------------------------------------------------------ */

static int open_flags(int lx)
{
    int f = lx & 3;
    if (lx & 0x40) f |= O_CREAT; if (lx & 0x80) f |= O_EXCL; if (lx & 0x200) f |= O_TRUNC;
    if (lx & 0x400) f |= O_APPEND; if (lx & 0x800) f |= O_NONBLOCK; if (lx & 0x10000) f |= O_DIRECTORY;
    if (lx & 0x20000) f |= O_NOFOLLOW; if (lx & 0x80000) f |= O_CLOEXEC;
    return f;
}
static int status_flags_back(int f)
{
    int lx = f & 3;
    if (f & O_APPEND) lx |= 0x400; if (f & O_NONBLOCK) lx |= 0x800;
    return lx;
}
struct lx_stat { uint64_t dev, ino, nlink; uint32_t mode, uid, gid, pad; uint64_t rdev; int64_t size, blksize, blocks;
                 int64_t atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns; int64_t unused[3]; };
static void put_stat(struct lx_stat *out, const struct stat *in)
{
    memset(out, 0, sizeof *out);
    out->dev = in->st_dev; out->ino = in->st_ino; out->nlink = in->st_nlink; out->mode = in->st_mode;
    if (root_len && link_shaped(in)) out->mode = 0120777;
    if (socket_shaped(in)) out->mode = 0140755;
    out->rdev = in->st_rdev; out->size = in->st_size; /* owner: root, as the program believes it is */
    out->blksize = 4096; out->blocks = in->st_blocks;
    out->atime = in->st_atim.tv_sec; out->atime_ns = in->st_atim.tv_nsec;
    out->mtime = in->st_mtim.tv_sec; out->mtime_ns = in->st_mtim.tv_nsec;
    out->ctime = in->st_ctim.tv_sec; out->ctime_ns = in->st_ctim.tv_nsec;
}
struct lx_utsname { char f[6][65]; };

/* Directory entries. The PS5 hands them out in blocks (64 KiB is needed on some of its
 * filesystems) of records: u32 file number, u16 record length, u8 type, u8 name length,
 * name. A Linux program asks with a much smaller buffer, so a block is kept for each open
 * folder and served across calls, each record rewritten as Linux's (u64 number, i64 offset,
 * u16 length, u8 type, name). */
struct folder { int used, at; char *block; };
static struct folder folders[1024];
static void folder_forget(int fd)
{
    if (fd < 0 || fd >= 1024 || !folders[fd].block) return;
    free(folders[fd].block);
    folders[fd].block = NULL;
}
static int proc_folder(const char *path, uint8_t *out, size_t room);
static long lx_getdents64(int fd, uint8_t *out, size_t capacity)
{
    if (fd < 0 || fd >= 1024) return -9;
    struct folder *f = &folders[fd];
    if (!f->block) {
        if (!(f->block = malloc(65536))) return -12;
        f->used = f->at = 0;
        if (root_len && fd_paths[fd] && !strncmp(fd_paths[fd], "/proc", 5)) f->used = proc_folder(fd_paths[fd], (uint8_t *)f->block, 65536); /* made up here; the real folder adds . and .. */
    }
    size_t used = 0;
    for (;;) {
        if (f->at >= f->used) {
            long base = 0;
            int got = getdirentries(fd, f->block, 65536, &base);
            if (got < 0) return used ? (long)used : -lx_errno(errno);
            f->used = got; f->at = 0;
            if (got == 0) return (long)used;
        }
        while (f->at + 8 <= f->used) {
            const uint8_t *record = (const uint8_t *)f->block + f->at;
            uint32_t number; memcpy(&number, record, 4);
            unsigned length = record[4] | (unsigned)record[5] << 8, name = record[7];
            if (length < 12 || f->at + (int)length > f->used || 8 + name >= length) { f->at = f->used; break; }
            size_t need = (19 + name + 1 + 7) & ~7ul;
            if (used + need > capacity) return used ? (long)used : -22;
            if (number) {
                uint64_t ino = number; int64_t off = 0; uint16_t reclen = (uint16_t)need;
                memcpy(out + used, &ino, 8); memcpy(out + used + 8, &off, 8); memcpy(out + used + 16, &reclen, 2);
                out[used + 18] = root_len && record[6] == DT_REG ? DT_UNKNOWN : record[6]; memcpy(out + used + 19, record + 8, name); memset(out + used + 19 + name, 0, need - 19 - name);
                used += need;
            }
            f->at += (int)length;
        }
        if (used) return (long)used;
    }
}

/* ---- the processes started from here ------------------------------------------------------- */

/* Kept in memory they all share, for /proc: the PS5 knows each of them only as "lxrun". A
 * process fills its own place in when it is made and when it becomes another program, and
 * gives it back when it ends; one that was killed is noticed when somebody looks. */
struct process { volatile int pid; int parent, terminal, threads; uint64_t started; char name[16], exe[256], command[512]; int command_size; volatile int ended; };
#define PROCESSES 256
static int my_terminal;       /* this process's controlling terminal, or -1 */
static struct process *processes, *process;
static uint64_t hundredths(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 100 + (uint64_t)t.tv_nsec / 10000000; }
static struct process *process_find(int pid)
{
    for (int i = 0; processes && i < PROCESSES; i++) if (processes[i].pid == pid) return &processes[i];
    return NULL;
}
static int process_there(struct process *p)
{
    int pid = p->pid;
    if (!pid) return 0;
    if (pid == getpid() || kill(pid, 0) == 0 || errno != ESRCH) return 1;
    __sync_bool_compare_and_swap(&p->pid, pid, 0);
    return 0;
}
static void process_start(void) /* the first one */
{
    void *shared = mmap(NULL, page_up(sizeof(struct process) * PROCESSES), PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    if (shared == MAP_FAILED) return;
    processes = shared; process = &processes[0];
    process->pid = getpid(); process->threads = 1; process->started = hundredths();
}
static void process_forked(int parent) /* in the new one */
{
    struct process *from = process;
    int pid = getpid();
    process = NULL;
    for (int look = 0; look < 2 && !process; look++) /* the second time, places of processes that were killed too */
        for (int i = 0; i < PROCESSES && processes && !process; i++)
            if ((look ? !process_there(&processes[i]) : !processes[i].pid) && __sync_bool_compare_and_swap(&processes[i].pid, 0, pid)) process = &processes[i];
    if (!process) return;
    if (from) { memcpy(process->name, from->name, sizeof process->name); memcpy(process->exe, from->exe, sizeof process->exe);
        memcpy(process->command, from->command, sizeof process->command); process->command_size = from->command_size; }
    else { process->name[0] = process->exe[0] = 0; process->command_size = 0; }
    process->ended = 0; process->parent = parent; process->terminal = my_terminal; process->threads = 1; process->started = hundredths();
}
/* A process that was replaced by one of its threads has the others suspended for good (see
 * threads_stop), and the PS5 does not let such a process end by itself: its exit never comes
 * back from the kernel. Being killed works. So it leaves its real status (as Linux's wait
 * gives it, plus a mark) in its place in the table, and kills itself; lx_wait hands that on. */
#define ENDED 0x1000000
static int threads_suspended;
__attribute__((noreturn)) static void process_end(int status)
{
    if (process) process->ended = status | ENDED;
    for (;;) sys3(37, getpid(), SIGKILL, 0);
}
__attribute__((noreturn)) static void leave_process(int code) { if (threads_suspended) process_end((code & 0xff) << 8); _exit(code); }
static void process_named(const char *path, const uint64_t *strings, int count) /* it is now this program, with these arguments */
{
    if (!process) return;
    const char *name = strrchr(path, '/');
    snprintf(process->name, sizeof process->name, "%s", name ? name + 1 : path);
    snprintf(process->exe, sizeof process->exe, "%s", path);
    int used = 0, room = (int)sizeof process->command;
    for (int i = 0; i < count && used < room; i++) { used += snprintf(process->command + used, (size_t)(room - used), "%s", (const char *)strings[i]) + 1; if (used > room) used = room; }
    process->command_size = used;
}

/* ---- the terminal ------------------------------------------------------------------------- */

/* The PS5 has no terminal device: a `run` program's input and output are a socket to
 * PS5Term. The settings a program reads and writes are kept here, in memory shared by every
 * process started from this one. PS5Term is told when single keys are wanted (ESC[?7727h),
 * when Ctrl+C is to arrive as a key (ESC[?7728h), and whether a line feed also returns to
 * the first column (ESC[20h). */
struct terminal {
    uint32_t iflag, oflag, cflag, lflag; uint8_t line, cc[19]; /* the first 36 bytes are Linux's termios */
    uint16_t rows, columns; int foreground, keys, interrupt_key, newline;
    /* for a pseudo-terminal (see pty_input): */
    struct { int pid, count; } holders[24]; /* which processes have the slave's end open, and how many descriptors each (see slave_gone) */
    volatile int holding;
    int uncounted;        /* more processes than there are places: the hang-up is then not worked out */
    volatile int used, busy;
    int owner;            /* the process that made it: the terminal is there while that one holds the master */
    uint16_t held;        /* bytes of the line being typed */
    uint8_t typed[1024];
};
/* Terminals live in memory every process shares. The first is the screen and keyboard of
 * PS5Term (if that is what started the runner); the others are pseudo-terminals, which the
 * PS5 does not have (posix_openpt: no such call) and are made here: see pty_open. */
#define TERMINALS 17
static struct terminal *terminals, *terminal;
/* What a descriptor is, when it is not simply the PS5's: the terminal, or one of the devices
 * a program expects and the PS5 does not let it open (/dev/null, zero, urandom). Those are
 * backed by the read end of a closed pipe and answered here. */
enum { FD_PLAIN, FD_TERMINAL, FD_PTY, FD_TIMER, FD_NETLINK, FD_SIGNAL, FD_NULL, FD_ZERO, FD_RANDOM, FD_EVENT };
static int16_t event_peer[1024]; /* for an event descriptor: the hidden end its counts are written to; for the master of a pseudo-terminal: its slave's end */
static uint8_t fd_kinds[1024];
static int fd_high = 2; /* the highest descriptor seen, so that exec need not ask about all 1024 */
static uint8_t fd_term[1024]; /* which terminal a descriptor of kind FD_TERMINAL or FD_PTY is on */
static struct { uint64_t every_ns, next_ns; uint8_t realtime, no_wait; } timers[1024]; /* for a timer descriptor (see lx_timer_set) */
static uint8_t once[1024]; /* watched by an epoll descriptor with EPOLLONESHOT */
static int terminal_fd = -1;
static int fd_kind(int fd) { return fd >= 0 && fd < 1024 ? fd_kinds[fd] : FD_PLAIN; }
static struct terminal *term_of(int fd) /* the terminal a descriptor is on, for both ends of a pseudo-terminal */
{
    if (!terminals || (fd_kind(fd) != FD_TERMINAL && fd_kind(fd) != FD_PTY)) return NULL;
    return fd_term[fd] ? &terminals[fd_term[fd]] : terminal;
}
static int fd_terminal(int fd) { return fd_kind(fd) == FD_TERMINAL && term_of(fd) != NULL; }
/* What goes with a descriptor when it is duplicated. */
static void slave_added(int fd);
static void fd_copy(int made, int from) { if (made >= 0 && made < 1024 && from >= 0 && from < 1024) { event_peer[made] = event_peer[from]; fd_term[made] = fd_term[from]; timers[made] = timers[from]; slave_added(made); } }
/* Hang-up. For each pseudo-terminal it is kept which processes have the slave's end open.
 * When a process lets go of its last descriptor of it and no other live process has one, the
 * socket is shut, so that whoever reads the master sees the end (as a terminal emulator
 * expects when the shell exits). A process that was killed is not asked: it is seen to be
 * gone the next time this is worked out. */
static struct terminal *slave_terminal(int fd) { return fd >= 0 && fd < 1024 && fd_kinds[fd] == FD_TERMINAL && fd_term[fd] && terminals ? &terminals[fd_term[fd]] : NULL; }
static void holder_note(struct terminal *t, int pid, int count, int only_if_new)
{
    int at = -1, spare = -1;
    while (__sync_lock_test_and_set(&t->holding, 1)) sys3(331, 0, 0, 0);
    for (int i = 0; i < 24; i++) { if (t->holders[i].pid == pid) at = i; else if (!t->holders[i].pid && spare < 0) spare = i; }
    if (at < 0 && spare >= 0) { at = spare; t->holders[at].pid = pid; t->holders[at].count = 0; }
    else if (at >= 0 && only_if_new) at = -2;
    if (at >= 0) t->holders[at].count += count; else if (at == -1) t->uncounted = 1;
    __sync_lock_release(&t->holding);
}
static void slave_added(int fd) { struct terminal *t = slave_terminal(fd); if (t) holder_note(t, getpid(), 1, 0); }
static void slave_gone(int fd)
{
    struct terminal *t = slave_terminal(fd);
    int left = 0, mine = getpid();
    if (!t) return;
    while (__sync_lock_test_and_set(&t->holding, 1)) sys3(331, 0, 0, 0);
    for (int i = 0; i < 24; i++) {
        if (!t->holders[i].pid) continue;
        if (t->holders[i].pid == mine) { if (t->holders[i].count > 0) t->holders[i].count--; }
        else if (kill(t->holders[i].pid, 0) != 0 && errno == ESRCH) t->holders[i].count = 0; /* gone without saying */
        if (t->holders[i].count <= 0) t->holders[i].pid = 0; else left += t->holders[i].count;
    }
    __sync_lock_release(&t->holding);
    if (!left && !t->uncounted) shutdown(fd, SHUT_RDWR);
}
static void slaves_leave(void) /* when the process ends */
{
    for (int fd = 0; fd <= fd_high && fd < 1024; fd++) slave_gone(fd);
}
/* A forked process has a copy of each descriptor. Noted by the parent as soon as it knows the
 * child's number, and by the child itself: whichever is first (the parent may close its own
 * copies at once, and the child may close or copy its own before the parent gets to run). */
static void slaves_forked(int pid)
{
    for (int number = 1; number < TERMINALS && terminals; number++) {
        int count = 0;
        if (!terminals[number].used) continue;
        for (int fd = 0; fd <= fd_high && fd < 1024; fd++) count += fd_kinds[fd] == FD_TERMINAL && fd_term[fd] == number;
        if (count) holder_note(&terminals[number], pid, count, 1);
    }
}
/* A hidden descriptor is closed with the last descriptor that uses it. */
static void peer_release(int fd)
{
    if (fd < 0 || fd >= 1024 || event_peer[fd] <= 0) return;
    int peer = event_peer[fd], others = 0;
    event_peer[fd] = 0;
    for (int i = 0; i <= fd_high && i < 1024; i++) if (i != fd && event_peer[i] == peer && (fd_kinds[i] == FD_EVENT || fd_kinds[i] == FD_PTY || fd_kinds[i] == FD_NETLINK)) others++;
    if (others) return;
    if (fd_kinds[fd] == FD_PTY && terminals && fd_term[fd] && terminals[fd_term[fd]].owner == getpid()) { /* not when a forked process closes its copy */
        struct terminal *t = &terminals[fd_term[fd]];
        if (t->foreground > 0) { kill(-t->foreground, SIGHUP); kill(-t->foreground, SIGCONT); } /* the terminal is gone: what ran on it is told */
        t->used = 0;
    }
    sys3(6, peer, 0, 0);
}
static void fd_mark(int fd, int kind) { if (fd >= 0 && fd < 1024) { fd_kinds[fd] = (uint8_t)kind; fd_term[fd] = 0; if (fd > fd_high) fd_high = fd; } }
/* The PS5 refuses to close the three descriptors a `run` program starts with ("not
 * permitted"), though it lets another be put in their place. A program that closes one
 * expects the number to be free and the next descriptor it opens to get it (a shell does
 * exactly this to give a background job no input). So such a descriptor is noted as gone,
 * pointed at a pipe nobody writes to, and the next new descriptor is moved into its number. */
static uint8_t fd_gone[8];
static int dead_fd = -1;
static void fd_path_set(int fd, const char *seen);
static long lx_close(int fd)
{
    long r = sys3(6, fd, 0, 0);
    if (r == -EPERM && fd >= 0 && fd < 8) {
        if (dead_fd < 0) {
            int ends[2];
            if (pipe(ends) == 0) { close(ends[1]); dead_fd = fcntl(ends[0], F_DUPFD, 901); close(ends[0]); }
        }
        if (dead_fd >= 0) dup2(dead_fd, fd);
        fd_gone[fd] = 1;
        return 0;
    }
    return r < 0 ? -lx_errno((int)-r) : 0;
}
/* A descriptor the PS5 just made: if a lower number is one the program closed, use that. */
static int settle(int fd)
{
    if (fd > fd_high) fd_high = fd;
    for (int v = 0; fd > 0 && v < 8 && v < fd; v++) {
        if (!fd_gone[v]) continue;
        int flags = fcntl(fd, F_GETFD);
        if (dup2(fd, v) < 0) break;
        if (flags > 0 && (flags & FD_CLOEXEC)) fcntl(v, F_SETFD, FD_CLOEXEC);
        sys3(6, fd, 0, 0);
        fd_gone[v] = 0;
        fd_kinds[v] = fd < 1024 ? fd_kinds[fd] : FD_PLAIN;
        if (fd < 1024) { fd_term[v] = fd_term[fd]; event_peer[v] = event_peer[fd]; fd_term[fd] = 0; event_peer[fd] = 0; }
        if (fd < 1024) { fd_kinds[fd] = FD_PLAIN; fd_path_set(v, fd_paths[fd]); fd_path_set(fd, NULL); }
        return v;
    }
    return fd;
}
static int device_kind(const char *path)
{
    if (!path || strncmp(path, "/dev/", 5)) return FD_PLAIN;
    if (!strcmp(path, "/dev/null")) return FD_NULL;
    if (!strcmp(path, "/dev/zero")) return FD_ZERO;
    if (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random")) return FD_RANDOM;
    if (!strcmp(path, "/dev/tty")) return FD_TERMINAL;
    if (!strcmp(path, "/dev/ptmx") || !strcmp(path, "/dev/pts/ptmx")) return FD_PTY;
    if (!strncmp(path, "/dev/pts/", 9) && path[9] >= '1' && path[9] <= '9' && atoi(path + 9) < TERMINALS) return FD_TERMINAL;
    return FD_PLAIN;
}
static int pts_number(const char *path) { return path && !strncmp(path, "/dev/pts/", 9) ? atoi(path + 9) : 0; }
static void terminal_tell(void)
{
    if (!terminal || terminal_fd < 0) return;
    int keys = !(terminal->lflag & 2), interrupt_key = !(terminal->lflag & 1), newline = 0; /* line ends are translated here (terminal_write) */
    char text[40]; int size = 0;
    if (keys != terminal->keys) size += snprintf(text + size, sizeof text - (size_t)size, "\033[?7727%c", keys ? 'h' : 'l');
    if (interrupt_key != terminal->interrupt_key) size += snprintf(text + size, sizeof text - (size_t)size, "\033[?7728%c", interrupt_key ? 'h' : 'l');
    if (newline != terminal->newline) size += snprintf(text + size, sizeof text - (size_t)size, "\033[20%c", newline ? 'h' : 'l');
    terminal->keys = keys; terminal->interrupt_key = interrupt_key; terminal->newline = newline;
    if (size) write(terminal_fd, text, (size_t)size);
}
static void terminal_defaults(struct terminal *t)
{
    static const uint8_t keys[19] = {3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22};
    memset(t, 0, __builtin_offsetof(struct terminal, used)); /* not who has it: that is settled by pty_open */
    t->held = 0;
    t->iflag = 0x100 | 0x400 | 0x4000; t->oflag = 1 | 4; t->cflag = 0xf | 0x30 | 0x80 | 0x400;
    t->lflag = 1 | 2 | 8 | 0x10 | 0x20 | 0x200 | 0x800 | 0x8000;
    memcpy(t->cc, keys, sizeof keys);
    t->rows = 24; t->columns = 80; t->used = 1;
}
static void terminal_start(void)
{
    void *shared = mmap(NULL, page_up(sizeof(struct terminal) * TERMINALS), PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    my_terminal = -1;
    if (shared == MAP_FAILED) return;
    terminals = shared;
    struct stat st;
    if (fstat(0, &st) != 0 || !S_ISSOCK(st.st_mode)) return; /* not started by PS5Term */
    struct terminal *t = terminals;
    if (!t) return;
    int keep = fcntl(0, F_DUPFD, 900);
    if (keep < 0) return;
    terminal_fd = keep;
    terminal_defaults(t);
    const char *rows = getenv("LINES"), *columns = getenv("COLUMNS");
    t->rows = (uint16_t)(rows && atoi(rows) > 0 ? atoi(rows) : 24);
    t->columns = (uint16_t)(columns && atoi(columns) > 0 ? atoi(columns) : 80);
    t->newline = 1; /* PS5Term starts a program in that mode; terminal_tell turns it off */
    terminal = t;
    my_terminal = 0;
    fd_mark(0, FD_TERMINAL); fd_mark(1, FD_TERMINAL); fd_mark(2, FD_TERMINAL);
    terminal_tell();
    say_returns = 1;
}
static void terminal_end(void)
{
    if (!terminal || !is_top) return;
    terminal->lflag |= 3; terminal->oflag |= 5;
    terminal_tell();
    if (terminal_fd >= 0) write(terminal_fd, "\033[20h", 5); /* as PS5Term had it */
}
/* What a terminal does to output and input: a line feed also returns to the first column
 * (ONLCR), and the Enter key's carriage return arrives as a line feed (ICRNL), when the
 * program has those settings on. */
static long terminal_write(int fd, const uint8_t *bytes, size_t size)
{
    struct terminal *terminal = term_of(fd);
    if ((terminal->oflag & 5) != 5) return result(write(fd, bytes, size));
    uint8_t out[4096];
    size_t done = 0;
    while (done < size) {
        size_t used = 0, taken = 0;
        while (done + taken < size && used + 2 <= sizeof out) {
            uint8_t byte = bytes[done + taken++];
            if (byte == '\n') out[used++] = '\r';
            out[used++] = byte;
        }
        for (size_t put = 0; put < used;) {
            ssize_t wrote = write(fd, out + put, used - put);
            if (wrote <= 0) return done ? (long)done : -lx_errno(errno);
            put += (size_t)wrote;
        }
        done += taken;
    }
    return (long)size;
}
static long terminal_read(int fd, uint8_t *bytes, size_t size)
{
    struct terminal *t = term_of(fd);
    if (fd_term[fd] && (t->lflag & 2) && t->cc[4]) { /* a pseudo-terminal: its input was seen to as it was typed (pty_input); the one thing left is the mark for "end of input" */
        long there = result(recv(fd, bytes, size, MSG_PEEK)); /* looked at first, so that nothing after the mark is taken with it */
        if (there <= 0) return there;
        long upto = there;
        for (long i = 0; i < there; i++) if (bytes[i] == t->cc[4]) { upto = i; break; }
        if (upto == 0) { uint8_t mark; if (read(fd, &mark, 1) < 0) return -lx_errno(errno); return 0; }
        return result(read(fd, bytes, (size_t)upto));
    }
    long got = result(read(fd, bytes, size));
    if (fd_term[fd]) return got;
    if (got > 0 && (t->iflag & 0x100)) for (long i = 0; i < got; i++) if (bytes[i] == '\r') bytes[i] = '\n';
    return got;
}

static const uint8_t to_bsd[32]; /* Linux signal number -> the PS5's; filled in below */
/* ---- pseudo-terminals ---------------------------------------------------------------------
 * A pair of connected sockets. The master's descriptor is one end; the other end is the
 * slave, opened as /dev/pts/N by the process that holds the master (a hidden copy is kept
 * for that, and for echo). What a kernel's terminal does to typed input is done when the
 * master is written to: carriage return to line feed, echo, collecting a line with erase
 * and kill, Ctrl+C and friends as signals to the terminal's foreground group. Output from
 * the slave gets its line ends in terminal_write, as for the real terminal. */
static long pty_open(int flags)
{
    int pair[2], number = 0;
    if (!terminals) return -6;
    for (int i = 1; i < TERMINALS; i++) if (terminals[i].used && terminals[i].owner > 0 && kill(terminals[i].owner, 0) != 0 && errno == ESRCH) terminals[i].used = 0; /* its maker is gone */
    for (int i = 1; i < TERMINALS && !number; i++) if (__sync_bool_compare_and_swap(&terminals[i].used, 0, 1)) { terminals[i].owner = getpid(); number = i; } /* its owner at once: a slot whose owner is gone is taken back */
    if (!number) return -28;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) { terminals[number].used = 0; return -lx_errno(errno); }
    int hidden = fcntl(pair[1], F_DUPFD, 720);
    close(pair[1]);
    if (hidden < 0) { close(pair[0]); terminals[number].used = 0; return -24; }
    int room = 256 * 1024; /* what is typed, or pasted, in one go fits */
    setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &room, sizeof room); setsockopt(hidden, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
    int fd = settle(pair[0]);
    if (fd >= 1024) { close(fd); close(hidden); terminals[number].used = 0; return -24; }
    terminal_defaults(&terminals[number]);
    fd_mark(fd, FD_PTY); folder_forget(fd); fd_path_set(fd, NULL);
    fd_term[fd] = (uint8_t)number;
    event_peer[fd] = (int16_t)hidden;
    if (hidden > fd_high) fd_high = hidden;
    fcntl(hidden, F_SETFD, FD_CLOEXEC); /* a program started from here gets the slave as its own descriptors, if at all */
    if (flags & 0x800) fcntl(fd, F_SETFL, O_NONBLOCK);
    if (flags & 0x80000) fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}
/* /dev/pts/N, or /dev/tty when the controlling terminal is a pseudo-terminal. */
static long pty_slave_open(int number, int flags)
{
    int from = -1;
    if (number <= 0 || number >= TERMINALS || !terminals || !terminals[number].used) return -2;
    for (int i = 0; i <= fd_high && i < 1024 && from < 0; i++) {
        if (fd_term[i] != number) continue;
        if (fd_kinds[i] == FD_PTY && event_peer[i] > 0) from = event_peer[i];
        else if (fd_kinds[i] == FD_TERMINAL) from = i;
    }
    if (from < 0) return -6; /* only where the master is, or a descriptor of the slave already */
    int fd = settle(dup(from));
    if (fd < 0) return -lx_errno(errno);
    if (fd >= 1024) { close(fd); return -24; }
    fd_mark(fd, FD_TERMINAL); folder_forget(fd); fd_path_set(fd, NULL);
    fd_term[fd] = (uint8_t)number;
    event_peer[fd] = 0;
    slave_added(fd);
    if (flags & 0x800) fcntl(fd, F_SETFL, O_NONBLOCK);
    if (flags & 0x80000) fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (!(flags & 0x100) && my_terminal < 0 && getsid(0) == getpid()) { my_terminal = number; if (process) process->terminal = number; terminals[number].foreground = getpgrp(); } /* not O_NOCTTY, by a session leader without one */
    return fd;
}
static void pty_put(int to, const uint8_t *bytes, size_t size)
{
    for (size_t put = 0; put < size;) {
        ssize_t wrote = send(to, bytes + put, size - put, MSG_NOSIGNAL);
        if (wrote < 0 && errno == EINTR) continue;
        if (wrote < 0 && errno == EAGAIN) { /* full, and this end does not wait: give the reader a little time rather than lose what was typed */
            struct pollfd room = {to, POLLOUT, 0};
            if (poll(&room, 1, 2000) > 0) continue;
        }
        if (wrote <= 0) return; /* nobody at the other end */
        put += (size_t)wrote;
    }
}
/* What the master is written goes through the line discipline (linedisc.h): to the slave's
 * reader, back to the master as echo, or to the terminal's foreground group as a signal. */
struct pty_ends { int master, echo_to; struct terminal *terminal; };
static void pty_to_reader(void *context, const uint8_t *bytes, size_t size) { pty_put(((struct pty_ends *)context)->master, bytes, size); }
/* Echo is for show and is read by the very process that is typing: it never waits (waiting could not end), and is dropped when there is no room. */
static void pty_echo(void *context, const uint8_t *bytes, size_t size) { send(((struct pty_ends *)context)->echo_to, bytes, size, MSG_DONTWAIT | MSG_NOSIGNAL); }
static void pty_signal(void *context, int lx)
{
    struct terminal *t = ((struct pty_ends *)context)->terminal;
    if (t->foreground > 0 && to_bsd[lx]) kill(-t->foreground, to_bsd[lx]);
}
static long pty_input(int fd, const uint8_t *bytes, size_t size)
{
    struct terminal *t = term_of(fd);
    struct pty_ends ends = {fd, fd >= 0 && fd < 1024 ? event_peer[fd] : 0, t};
    if (!t || ends.echo_to <= 0) return -5;
    while (__sync_lock_test_and_set(&t->busy, 1)) sys3(331, 0, 0, 0);
    struct linedisc line = {t->iflag, t->oflag, t->lflag, t->cc, t->typed, &t->held, sizeof t->typed, &ends, pty_to_reader, pty_echo, pty_signal};
    linedisc_input(&line, bytes, size);
    __sync_lock_release(&t->busy);
    return (long)size;
}
static uint32_t console_address(void);
static long lx_ioctl(int fd, unsigned long request, uint64_t argument)
{
    request &= 0xffffffffu; /* the number is 32 bits; programs pass it sign-extended */
    if (request == 0x5421) { /* FIONBIO */
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0) return -lx_errno(errno);
        return result(fcntl(fd, F_SETFL, *(int *)argument ? flags | O_NONBLOCK : flags & ~O_NONBLOCK));
    }
    if (request == 0x541b) { int waiting = 0; if (ioctl(fd, FIONREAD, &waiting) != 0) return -lx_errno(errno); *(int *)argument = waiting; return 0; }
    if (request == 0x5451 || request == 0x5450) return result(fcntl(fd, F_SETFD, request == 0x5451 ? FD_CLOEXEC : 0));
    if (request >= 0x8910 && request <= 0x8942 && argument) { /* about a network interface, by name or number (see netlink_request for the two there are) */
        struct { char name[16]; union { int32_t number; int16_t flags; struct { uint16_t family, port; uint32_t address; } in; uint8_t raw[24]; }; } *ask = (void *)argument;
        int which = !strcmp(ask->name, "lo") ? 1 : !strcmp(ask->name, "eth0") ? 2 : 0;
        if (request == 0x8912) { /* SIOCGIFCONF: {length, where}: the list of interfaces with their addresses */
            struct { int32_t length, pad; uint8_t *list; } *all = (void *)argument;
            int room = all->length / 40, made = 0;
            for (int i = 1; i <= 2 && all->list && made < room; i++, made++) {
                uint8_t *one = all->list + made * 40;
                uint32_t address = i == 1 ? 0x0100007f : console_address();
                memset(one, 0, 40); strcpy((char *)one, i == 1 ? "lo" : "eth0"); one[16] = 2; memcpy(one + 20, &address, 4);
            }
            all->length = (all->list ? made : 2) * 40;
            return 0;
        }
        if (request == 0x8910) { if (ask->number != 1 && ask->number != 2) return -19; strcpy(ask->name, ask->number == 1 ? "lo" : "eth0"); return 0; } /* SIOCGIFNAME */
        if (!which) return -19;
        memset(ask->raw, 0, sizeof ask->raw);
        switch (request) {
        case 0x8933: ask->number = which; return 0;                                              /* SIOCGIFINDEX */
        case 0x8913: ask->flags = (int16_t)(which == 1 ? 0x1 | 0x8 | 0x40 : 0x1 | 0x2 | 0x40 | 0x1000); return 0; /* SIOCGIFFLAGS */
        case 0x8921: ask->number = which == 1 ? 65536 : 1500; return 0;                          /* SIOCGIFMTU */
        case 0x8915: ask->in.family = 2; ask->in.address = which == 1 ? 0x0100007f : console_address(); return 0; /* SIOCGIFADDR */
        case 0x891b: ask->in.family = 2; ask->in.address = which == 1 ? 0x000000ff : 0x00ffffff; return 0;        /* SIOCGIFNETMASK */
        case 0x8927: ask->in.family = which == 1 ? 772 : 1; return 0;                            /* SIOCGIFHWADDR: all zeros */
        case 0x8942: ask->number = 1000; return 0;                                               /* SIOCGIFTXQLEN */
        default: return -22;
        }
    }
    struct terminal *t = term_of(fd);
    if (!t) return -25;
    if (fd_kind(fd) == FD_PTY) switch (request) { /* the master's own */
    case 0x80045430: *(unsigned *)argument = fd_term[fd]; return 0; /* TIOCGPTN */
    case 0x40045431: return 0;                                      /* TIOCSPTLCK */
    case 0x80045439: *(int *)argument = 0; return 0;                /* TIOCGPTLCK */
    case 0x5420: return *(int *)argument ? -22 : 0;                 /* TIOCPKT: not in packets */
    default: break;
    }
    switch (request) {
    case 0x5401: memcpy((void *)argument, t, 36); return 0;
    case 0x5402: case 0x5403: case 0x5404: memcpy(t, (void *)argument, 36); if (t == terminal) terminal_tell(); return 0;
    case 0x5413: { uint16_t size[4] = {t->rows, t->columns, 0, 0}; memcpy((void *)argument, size, 8); return 0; }
    case 0x5414: { uint16_t size[4]; memcpy(size, (void *)argument, 8);
        int changed = t->rows != size[0] || t->columns != size[1];
        t->rows = size[0]; t->columns = size[1];
        if (changed && t != terminal && t->foreground > 0) kill(-t->foreground, SIGWINCH);
        return 0; }
    case 0x540f: *(int *)argument = t->foreground ? t->foreground : getpgrp(); return 0;
    case 0x5410: t->foreground = *(int *)argument; return 0;
    case 0x540e: my_terminal = fd_term[fd]; if (!t->foreground || t != terminal) t->foreground = getpgrp(); return 0; /* TIOCSCTTY */
    case 0x5422: my_terminal = -1; return 0;                                                                   /* TIOCNOTTY */
    case 0x5409: case 0x540b: return 0; /* break, flush */
    case 0x5429: *(int *)argument = getsid(0); return 0;
    default: return -25;
    }
}

/* ---- signals ------------------------------------------------------------------------------ */

/* Linux signal number <-> the PS5's (FreeBSD's). */
static const uint8_t to_bsd[32] = {0, 1, 2, 3, 4, 5, 6, 10, 8, 9, 30, 11, 31, 13, 14, 15, 0, 20, 19, 17, 18, 21, 22, 16, 24, 25, 26, 27, 28, 23, 0, 12};
static const uint8_t to_linux[32] = {0, 1, 2, 3, 4, 5, 6, 0, 8, 9, 7, 11, 31, 13, 14, 15, 23, 19, 20, 18, 17, 21, 22, 29, 24, 25, 26, 27, 28, 0, 10, 12};
struct lx_action { uint64_t handler, flags, restorer, mask; };
static struct lx_action actions[65];
static volatile uint64_t waiting;   /* arrived while the runner was busy; delivered at the next system call */
struct raw_sigaction { void *handler; int flags; uint32_t mask[4]; };
static void on_trap(int sig, void *info, uint64_t *context);
static void on_signal(int sig, uint8_t *info, uint64_t *context);
static void on_fault(int sig, void *info, uint64_t *context);

/* The signals the runner needs for itself are never held back. */
static int ours(int bsd) { return bsd == SIGILL || bsd == SIGSEGV || bsd == SIGBUS || bsd == SIGFPE || bsd == SIGSYS || bsd == SIGTRAP; }
/* Measured on firmware 13.60: in a forked process the kernel cannot be relied on to run a
 * signal handler (about one first delivery in ten ends the process instead, more under
 * load), while everything that involves no handler is dependable. So only the first process
 * has its signals delivered by the kernel. A forked process holds back every signal the
 * program has a handler for, and collects those that arrived (sigtimedwait) each time it
 * handles a system call; the program's handler is then entered from there. */
static int collected_signals;
static uint32_t caught_bsd; /* PS5 signal numbers the program has handlers for, as a mask */
static uint64_t signals_read; /* Linux numbers, bit n-1: those a signalfd was made for. They are kept even with no handler (SIGCHLD would be dropped) */
static void held_signal(int sig) { (void)sig; } /* never runs: its signals are always held back */
static void plain_mask(uint64_t lx, uint32_t out[4])
{
    out[0] = out[1] = out[2] = out[3] = 0;
    for (int n = 1; n < 32; n++)
        if ((lx >> (n - 1) & 1) && to_bsd[n] && !ours(to_bsd[n]) && to_bsd[n] != SIGKILL && to_bsd[n] != SIGSTOP)
            out[0] |= 1u << (to_bsd[n] - 1);
}
static void host_mask(uint64_t lx, uint32_t out[4])
{
    plain_mask(lx, out);
    if (collected_signals) out[0] |= caught_bsd;
}
/* Asking the kernel costs as much as a system call itself, so it is asked at most about once
 * a millisecond (by the CPU's cycle counter), and whenever the program is about to wait. */
static uint64_t collected_at;
static uint64_t cycles(void) { uint32_t low, high; __asm__ volatile("rdtsc" : "=a"(low), "=d"(high)); return (uint64_t)high << 32 | low; }
static int collect_due(void) { return collected_signals && caught_bsd && cycles() - collected_at > 3000000; }
static void collect(int now)
{
    uint32_t set[4] = {caught_bsd, 0, 0, 0};
    struct timespec none = {0, 0};
    if (!now && !collect_due()) return;
    collected_at = cycles();
    while (collected_signals && set[0]) {
        long got = sys6(345, (long)set, 0, (long)&none, 0, 0, 0); /* sigtimedwait: take one that is pending */
        if (got <= 0 || got >= 32 || !to_linux[got]) break;
        waiting |= 1ull << (to_linux[got] - 1);
        set[0] &= ~(1u << (got - 1));
    }
}
/* A forked process keeps the signals its program handles held back (see above), so they do
 * not interrupt a wait: a server sitting in its event loop would notice Ctrl+C only when
 * something else woke it. The PS5's kqueue can say "a signal was sent" without anything being
 * delivered. One is kept for that (made again in each process: a kqueue is not handed down),
 * and the waits a program idles in (epoll, poll, sleep) watch it and answer "interrupted". */
static int signal_queue = -1, signal_queue_of;
static uint32_t signal_queue_has;
static int signal_children; /* also note when a child ends, whether or not the program handles that (see lx_wait) */
struct kevent11 { uint64_t ident; int16_t filter; uint16_t flags; uint32_t fflags; int64_t data; uint64_t udata; };
static int signal_wake(void)
{
    if (!collected_signals || !(caught_bsd | (signal_children ? 1u << (SIGCHLD - 1) : 0))) return -1;
    uint32_t wanted = caught_bsd | (signal_children ? 1u << (SIGCHLD - 1) : 0);
    if (signal_queue < 0 || signal_queue_of != my_pid) {
        long made = sys3(362, 0, 0, 0);
        if (made < 0) return -1;
        int high = fcntl((int)made, F_DUPFD, 760);
        sys3(6, made, 0, 0);
        if (high < 0) return -1;
        if (high > fd_high) fd_high = high;
        signal_queue = high; signal_queue_of = my_pid; signal_queue_has = 0;
    }
    for (int bsd = 1; bsd < 32; bsd++) {
        uint32_t bit = 1u << (bsd - 1);
        if (!((wanted ^ signal_queue_has) & bit)) continue;
        struct kevent11 change = {(uint64_t)bsd, -6, wanted & bit ? 0x0001 : 0x0002, 0, 0, 0}; /* EVFILT_SIGNAL: add or delete */
        sys6(363, signal_queue, (long)&change, 1, 0, 0, 0);
    }
    signal_queue_has = wanted;
    return signal_queue;
}
static int signal_woke(void) /* take what it has to say; whether it had anything */
{
    struct kevent11 got[8];
    struct timespec none = {0, 0};
    return signal_queue >= 0 && sys6(363, signal_queue, 0, 0, (long)got, 8, (long)&none) > 0;
}
/* Whether what woke a wait is something the program is to be told about: a signal it has a
 * handler for and is not holding back. */
static int signal_ready(void)
{
    collect(1);
    for (uint64_t ready = waiting & ~blocked; ready; ready &= ready - 1) { int lx = __builtin_ctzll(ready) + 1; if (actions[lx].handler != 1) return 1; }
    return 0;
}
static void set_blocked(uint64_t lx)
{
    uint32_t mask[4];
    blocked = lx & ~((1ull << 8) | (1ull << 18)); /* never KILL (9) or STOP (19) */
    host_mask(blocked, mask);
    sys3(340, 3, mask, 0); /* sigprocmask(SIG_SETMASK) */
}
static void host_action(int bsd, void *handler)
{
    struct raw_sigaction action; memset(&action, 0, sizeof action);
    action.handler = handler;
    action.flags = (uintptr_t)handler > 1 ? 0x40 | 0x10 : 0; /* SA_SIGINFO, SA_NODEFER: handlers do not always return through the kernel */
    sys3(416, bsd, &action, 0);
}
/* Signals that reach the first process from PS5Term (Ctrl+C is a SIGINT to it alone) are
 * passed to the terminal's foreground group, as a terminal would. */
static int forwarded(int bsd) { return bsd == SIGINT || bsd == SIGTERM || bsd == SIGHUP || bsd == SIGQUIT; }
static int ignored_unless_handled(int bsd) { return bsd == SIGCHLD || bsd == SIGURG || bsd == SIGWINCH || bsd == SIGCONT || bsd == SIGIO || bsd == SIGTSTP || bsd == SIGTTIN || bsd == SIGTTOU; } /* or stops, which works */
static void sync_action(int lx)
{
    int bsd = lx < 32 ? to_bsd[lx] : 0;
    if (!bsd || ours(bsd) || bsd == SIGKILL || bsd == SIGSTOP) return;
    uint64_t handler = actions[lx].handler;
    if (collected_signals) {
        if (handler > 1 || (!handler && ((signals_read >> (lx - 1) & 1) || (threads_suspended && !ignored_unless_handled(bsd))))) { caught_bsd |= 1u << (bsd - 1); host_action(bsd, (void *)held_signal); }
        else { caught_bsd &= ~(1u << (bsd - 1)); host_action(bsd, (void *)(uintptr_t)handler); }
        set_blocked(blocked);
        return;
    }
    if (handler == 0 && (signals_read >> (lx - 1) & 1)) host_action(bsd, (void *)held_signal); /* held back by the program's own mask, and read */
    else if (handler > 1 || (is_top && forwarded(bsd))) host_action(bsd, (void *)on_signal);
    else host_action(bsd, (void *)(uintptr_t)handler);
}
/* What a signal does when the program has no handler for it. */
static void default_action(int bsd)
{
    if (bsd == SIGCHLD || bsd == SIGURG || bsd == SIGWINCH || bsd == SIGCONT || bsd == SIGIO) return;
    if (bsd != SIGTSTP && bsd != SIGTTIN && bsd != SIGTTOU && bsd != SIGSTOP) slaves_leave(); /* about to end */
    terminal_end();
    if (threads_suspended && bsd != SIGTSTP && bsd != SIGTTIN && bsd != SIGTTOU && bsd != SIGSTOP) process_end(bsd < 32 && to_linux[bsd] ? to_linux[bsd] : bsd);
    host_action(bsd, NULL);
    uint32_t none[4] = {0, 0, 0, 0};
    sys3(340, 3, none, 0);
    kill(getpid(), bsd);
    _exit(128 + bsd);
}


/* Put the program into its handler for `lx`: a Linux signal frame on its stack (return
 * address, context, details, vector registers), its registers set as a call would. When
 * the handler returns it makes the rt_sigreturn system call, which undoes this. */
static void deliver(int lx, uint64_t *context, const uint8_t *vectors, uint64_t mask_after)
{
    struct lx_action *action = &actions[lx];
    /* Well below this function's own frame: the kernel's saved context and the runner's
     * frames sit on the program's stack just under its stack pointer, and are in use until
     * the handler is entered. */
    uint64_t sp = (context[R_RSP] - 128 - 512) & ~63ul;
    struct thread *thread = me();
    int other_stack = (action->flags & 0x08000000) && thread->alt_size && !(context[R_RSP] - thread->alt_stack < thread->alt_size); /* SA_ONSTACK, and not on it already */
    if (other_stack) sp = (thread->alt_stack + thread->alt_size - 512) & ~63ul;
    else if (!on_own_stack) { uint64_t below = ((uint64_t)__builtin_frame_address(0) - 32768 - 512) & ~63ul; if (below < sp) sp = below; }
    uint8_t *saved_vectors = (uint8_t *)sp;
    memcpy(saved_vectors, vectors, 512);
    sp = ((sp - 448) & ~15ul) - 8;
    uint64_t *frame = (uint64_t *)sp;
    memset(frame, 0, 448);
    frame[0] = action->restorer;
    uint64_t *uc = frame + 1, *g = uc + 5;
    static const uint8_t order[18] = {R_R8, R_R9, R_R10, R_R11, R_R12, R_R13, R_R14, R_R15, R_RDI, R_RSI, R_RBP, R_RBX, R_RDX, R_RAX, R_RCX, R_RSP, R_RIP, R_RFLAGS};
    for (int i = 0; i < 18; i++) g[i] = context[order[i]];
    uc[2] = thread->alt_stack; uc[3] = thread->alt_size ? (other_stack || context[R_RSP] - thread->alt_stack < thread->alt_size ? 1 : 0) : 2; uc[4] = thread->alt_size; /* uc_stack */
    g[18] = 0x33 | 0x2bull << 48;
    g[23] = (uint64_t)saved_vectors;
    uc[37] = mask_after;
    uint64_t *details = frame + 39;
    *(int *)details = lx;
    context[R_RIP] = action->handler; context[R_RDI] = (uint64_t)lx; context[R_RSI] = (uint64_t)details;
    context[R_RDX] = (uint64_t)uc; context[R_RSP] = sp; context[R_RAX] = 0; context[R_RFLAGS] &= ~0x400ul;
    uint64_t now = blocked | action->mask;
    if (!(action->flags & 0x40000000)) now |= 1ull << (lx - 1); /* not SA_NODEFER */
    if (action->flags & 0x80000000) { action->handler = 0; sync_action(lx); } /* SA_RESETHAND */
    waiting &= ~(1ull << (lx - 1));
    set_blocked(now);
}
static void undo_deliver(uint64_t *context)
{
    uint64_t *uc = (uint64_t *)context[R_RSP], *g = uc + 5;
    static const uint8_t order[18] = {R_R8, R_R9, R_R10, R_R11, R_R12, R_R13, R_R14, R_R15, R_RDI, R_RSI, R_RBP, R_RBX, R_RDX, R_RAX, R_RCX, R_RSP, R_RIP, R_RFLAGS};
    for (int i = 0; i < 18; i++) context[order[i]] = g[i];
    if (g[23]) memcpy(fpu_state, (void *)g[23], 512);
    set_blocked(uc[37]);
}
/* The next signal that is waiting and not held back, with a handler: its number, or 0.
 * Ones without a handler are acted on here. */
static int next_waiting(int now)
{
    collect(now);
    for (;;) {
        uint64_t ready = waiting & ~blocked;
        if (!ready) return 0;
        int lx = __builtin_ctzll(ready) + 1;
        if (actions[lx].handler > 1) return lx;
        waiting &= ~(1ull << (lx - 1));
        if (actions[lx].handler == 0) default_action(to_bsd[lx]);
    }
}

/* Resume the program from a saved context: its registers, flags and stack, then a jump to
 * its next instruction. The two scratch words sit below the 128-byte red zone the Linux ABI
 * lets a function use under its stack pointer. */
__attribute__((naked, noreturn)) static void resume(uint64_t *context)
{
    __asm__("fxrstor64 %gs:0x200\n"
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

/* Back to the program. If the kernel's own return from a handler can carry everything (found
 * out at start), the context is completed and the caller returns; that way is safe against
 * another signal arriving meanwhile, and restores the wide vector registers too. Otherwise
 * the registers are loaded here and the program is jumped to. */
static void leave(uint64_t *context)
{
    if (by_kernel) {
        for (int i = 0; i < fs_count; i++) context[fs_slots[i]] = guest_fs;
        memcpy((uint8_t *)context + fp_offset, fpu_state, 512);
        host_mask(blocked, (uint32_t *)((uint8_t *)context + mask_offset));
        return;
    }
    set_fs(guest_fs);
    resume(context);
}

/* A signal from outside (a child ended, Ctrl+C, a timer). Entered straight from the kernel,
 * possibly with the program's thread pointer live. If it interrupted the program and the
 * program has a handler, the program goes into it now; if it interrupted this runner, it is
 * noted and delivered when the system call in progress is done. */
static void on_signal(int bsd, uint8_t *info, uint64_t *context)
{
    uint8_t vectors[512] __attribute__((aligned(64)));
    __asm__ volatile("fxsave64 %0" : "=m"(vectors));
    uint64_t live = get_fs();
    set_fs(host_fs);
    int saved = errno;
    int lx = bsd < 32 ? to_linux[bsd] : 0;
    (void)info;
    if (is_top && group_leader && forwarded(bsd)) {
        /* Pass it on once. If this process is in the group it was passed to, it arrives a
         * second time, and that one is acted on here. */
        static volatile int8_t passed[32];
        if (passed[bsd] > 0) passed[bsd]--;
        else {
            int group = terminal && terminal->foreground ? terminal->foreground : my_pid, mine = getpgrp() == group;
            if (mine) passed[bsd]++;
            if (kill(-group, bsd) == 0) { errno = saved; set_fs(live); return; }
            if (mine) passed[bsd]--;
        }
    }
    if (lx && actions[lx].handler == 1) { errno = saved; set_fs(live); return; }
    if (lx && in_program(context[R_RIP]) && !(blocked >> (lx - 1) & 1)) {
        if (actions[lx].handler == 0) { default_action(bsd); errno = saved; set_fs(live); return; }
        guest_fs = live;
        memcpy(fpu_state, fp_offset >= 0 ? (uint8_t *)context + fp_offset : vectors, 512);
        deliver(lx, context, fpu_state, blocked);
        errno = saved;
        leave(context);
        return;
    }
    if (lx) waiting |= 1ull << (lx - 1);
    errno = saved;
    set_fs(live);
}

/* A fault in the program: say where and end, as a shell would report a crash. */
/* A program crashed: say where, in terms of its files ("libc.musl-x86_64.so.1 + 0x1234" can be
 * looked up with addr2line or objdump on that file), and keep a fuller report in
 * /data/ps5term/crash. The "calls" are the stack's words that are return addresses into the
 * program's code and follow a call instruction: likely callers, innermost first, not a
 * proven chain. */
static const char *where(uint64_t address, char *text, size_t room)
{
    for (int i = 0; i < nmodules; i++)
        if (address - modules[i].start < modules[i].size) { snprintf(text, room, "%s + 0x%llx", modules[i].name, (unsigned long long)(address - modules[i].start + modules[i].offset)); return text; }
    snprintf(text, room, "0x%llx (%s)", (unsigned long long)address, in_program(address) ? "the program's memory, no file" : "not the program's code");
    return text;
}
static int readable(uint64_t address) { return address > 0x10000 && sys6(65, (long)page_down(address), HOST_PAGE, 1, 0, 0, 0) >= 0; } /* msync says whether it is mapped */
static void crash_line(int file, int screen, const char *format, ...)
{
    char line[400];
    va_list list;
    va_start(list, format);
    int size = vsnprintf(line, sizeof line - 1, format, list);
    va_end(list);
    if (size > (int)sizeof line - 2) size = (int)sizeof line - 2;
    line[size] = '\n';
    if (file >= 0) write(file, line, (size_t)size + 1);
    if (screen) { line[size] = 0; say("%s\n", line); }
}
static void crash_report(int sig, int lx, const uint64_t *context, uint64_t touched)
{
    static const char *const names[] = {"", "SIGHUP", "SIGINT", "SIGQUIT", "SIGILL (not an instruction the CPU has)", "SIGTRAP", "SIGABRT", "SIGBUS (bad memory access)", "SIGFPE (arithmetic)", "SIGKILL", "SIGUSR1", "SIGSEGV (bad memory access)"};
    char text[160], path[96];
    uint64_t rip = context[R_RIP], rsp = context[R_RSP];
    int file = -1;
    mkdir("/data/ps5term/crash", 0777);
    /* Twenty places, the oldest written over: a test suite that crashes on purpose does not fill the disk. */
    time_t oldest = 0;
    for (int slot = 0; slot < 20; slot++) {
        char candidate[96];
        struct stat st;
        snprintf(candidate, sizeof candidate, "/data/ps5term/crash/lx-%02d.txt", slot);
        if (stat(candidate, &st) != 0) { strcpy(path, candidate); break; }
        if (!slot || st.st_mtime < oldest) { oldest = st.st_mtime; strcpy(path, candidate); }
    }
    file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    crash_line(file, 1, "[lxrun: %s crashed: %s]", exe_path, lx > 0 && lx < 12 ? names[lx] : "a signal");
    crash_line(file, 1, "[  at %s, touching 0x%llx]", where(rip, text, sizeof text), (unsigned long long)touched);
    crash_line(file, 0, "process %d, PS5 signal %d (Linux %d), instruction at 0x%llx, at %lld seconds since 1970", my_pid, sig, lx, (unsigned long long)rip, (long long)time(NULL));
    crash_line(file, 0, "registers:");
    crash_line(file, 0, "  rax %016llx rbx %016llx rcx %016llx rdx %016llx", (unsigned long long)context[R_RAX], (unsigned long long)context[R_RBX], (unsigned long long)context[R_RCX], (unsigned long long)context[R_RDX]);
    crash_line(file, 0, "  rsi %016llx rdi %016llx rbp %016llx rsp %016llx", (unsigned long long)context[R_RSI], (unsigned long long)context[R_RDI], (unsigned long long)context[R_RBP], (unsigned long long)rsp);
    crash_line(file, 0, "  r8  %016llx r9  %016llx r10 %016llx r11 %016llx", (unsigned long long)context[R_R8], (unsigned long long)context[R_R9], (unsigned long long)context[R_R10], (unsigned long long)context[R_R11]);
    crash_line(file, 0, "  r12 %016llx r13 %016llx r14 %016llx r15 %016llx", (unsigned long long)context[R_R12], (unsigned long long)context[R_R13], (unsigned long long)context[R_R14], (unsigned long long)context[R_R15]);
    crash_line(file, 0, "  flags %llx", (unsigned long long)context[R_RFLAGS]);
    if (in_program(rip) && readable(rip - 16) && readable(rip + 16)) {
        const uint8_t *code = (const uint8_t *)rip;
        char hex[2][64];
        for (int i = 0; i < 16; i++) { snprintf(hex[0] + i * 3, 4, "%02x ", code[i - 16]); snprintf(hex[1] + i * 3, 4, "%02x ", code[i]); }
        crash_line(file, 0, "code before: %s", hex[0]);
        crash_line(file, 0, "code there:  %s", hex[1]);
    }
    crash_line(file, 0, "calls (likely, innermost first):");
    int found = 0;
    for (uint64_t at = rsp & ~7ull, page = 0; found < 24 && at < (rsp & ~7ull) + 16384; at += 8) {
        if (page_down(at) != page) { page = page_down(at); if (!readable(at)) break; }
        uint64_t word = *(const uint64_t *)at;
        int in_code = 0;
        for (int i = 0; i < nmodules && !in_code; i++) in_code = word - modules[i].start < modules[i].size && word - modules[i].start >= 8;
        if (!in_code || !readable(word - 8)) continue;
        const uint8_t *before = (const uint8_t *)word;
        if (before[-5] != 0xe8 && before[-2] != 0xff && before[-3] != 0xff && before[-6] != 0xff && before[-7] != 0xff) continue; /* not after a call */
        crash_line(file, found < 4, found < 4 ? "[  called from %s]" : "  called from %s", where(word, text, sizeof text));
        found++;
    }
    if (!found) crash_line(file, 0, "  (none found)");
    crash_line(file, 0, "files in memory:");
    for (int i = 0; i < nmodules; i++) crash_line(file, 0, "  %012llx-%012llx file offset 0x%llx %s", (unsigned long long)modules[i].start, (unsigned long long)(modules[i].start + modules[i].size), (unsigned long long)modules[i].offset, modules[i].name);
    if (file >= 0) { close(file); say("[  full report: %s]\n", path); }
}
static void on_fault(int sig, void *info, uint64_t *context)
{
    uint64_t live = get_fs();
    set_fs(host_fs);
    uint64_t rip = context[R_RIP], address = *(uint64_t *)((uint8_t *)info + 24);
    int lx = sig < 32 ? to_linux[sig] : 0;
    if (lx && in_program(rip) && actions[lx].handler > 1 && by_kernel && fp_offset >= 0) { /* the program has a handler for this */
        guest_fs = live;
        memcpy(fpu_state, (uint8_t *)context + fp_offset, 512);
        deliver(lx, context, fpu_state, blocked);
        ((uint64_t *)context[R_RSI])[2] = address; /* si_addr */
        leave(context);
        return;
    }
    static volatile int reporting; /* a fault while reading the crashed program's memory for the report: no second report */
    if (__sync_lock_test_and_set(&reporting, 1)) { terminal_end(); leave_process(128 + sig); }
    crash_report(sig, lx, context, address);
    slaves_leave();
    terminal_end();
    leave_process(128 + sig);
}

static long lx_sigaction(int lx, const struct lx_action *new_action, struct lx_action *old_action)
{
    if (lx < 1 || lx > 64) return -22;
    if (old_action) *old_action = actions[lx];
    if (new_action) {
        if (lx == 9 || lx == 19) return -22;
        actions[lx] = *new_action;
        sync_action(lx);
    }
    return 0;
}
/* Wait for a signal with `mask` in force; the handler then runs with the mask from before.
 * The context's instruction pointer is already past the call. */
static void lx_sigsuspend(uint64_t mask, uint64_t *context)
{
    uint64_t before = blocked;
    uint32_t all[4] = {~0u, 0, 0, 0}, wanted[4];
    all[0] &= ~(1u << (SIGILL - 1) | 1u << (SIGSEGV - 1) | 1u << (SIGBUS - 1) | 1u << (SIGFPE - 1) | 1u << (SIGSYS - 1) | 1u << (SIGTRAP - 1));
    blocked = mask & ~((1ull << 8) | (1ull << 18));
    int lx;
    if (collected_signals) {
        for (;;) {
            if ((lx = next_waiting(1)) != 0) break;
            plain_mask(blocked, wanted);
            uint32_t arriving[4] = {caught_bsd & ~wanted[0], 0, 0, 0};
            if (arriving[0]) { /* wait for one of those the program wants now */
                long got = sys6(345, (long)arriving, 0, 0, 0, 0, 0);
                if (got > 0 && got < 32 && to_linux[got]) waiting |= 1ull << (to_linux[got] - 1);
            } else { host_mask(blocked, wanted); sys3(341, wanted, 0, 0); } /* nothing it handles can arrive: only an ending signal ends this */
        }
    } else {
        host_mask(blocked, wanted);
        for (;;) {
            sys3(340, 3, all, 0);
            if ((lx = next_waiting(1)) != 0) break;
            sys3(341, wanted, 0, 0); /* sigsuspend: lets the wanted ones in, and waits */
        }
    }
    context[R_RAX] = (uint64_t)-4;
    blocked = before;
    deliver(lx, context, fpu_state, before);
}

/* ---- starting a program ------------------------------------------------------------------- */

struct elf_header { uint8_t ident[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff;
                    uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct elf_segment { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct image { struct elf_header head; struct elf_segment segments[32]; uint64_t bias, phdr; char loader[256]; };

static long image_check(int fd, struct image *image)
{
    struct elf_header *head = &image->head;
    if (pread(fd, head, sizeof *head, 0) != sizeof *head || memcmp(head->ident, "\177ELF\2\1", 6) != 0 || head->machine != 62 ||
        (head->type != 2 && head->type != 3) || head->phentsize != sizeof(struct elf_segment) || head->phnum > 32 || !head->phnum)
        return -8;
    if (pread(fd, image->segments, sizeof(struct elf_segment) * head->phnum, (off_t)head->phoff) != (ssize_t)(sizeof(struct elf_segment) * head->phnum))
        return -8;
    image->loader[0] = 0;
    for (int i = 0; i < head->phnum; i++) {
        struct elf_segment *s = &image->segments[i];
        if (s->type != 3) continue;
        if (s->filesz >= sizeof image->loader || pread(fd, image->loader, s->filesz, (off_t)s->offset) != (ssize_t)s->filesz) return -8;
        image->loader[s->filesz] = 0;
    }
    return 0;
}
/* Place a checked image in memory: one writable and executable block, the segments read in,
 * system calls replaced. A fixed-address program goes where it asks. */
static long image_place(int fd, struct image *image)
{
    struct elf_header *head = &image->head;
    uint64_t low = ~0ull, high = 0;
    for (int i = 0; i < head->phnum; i++) {
        struct elf_segment *s = &image->segments[i];
        if (s->type != 1) continue;
        if ((s->vaddr & ~0xffful) < low) low = s->vaddr & ~0xffful;
        if (s->vaddr + s->memsz > high) high = s->vaddr + s->memsz;
    }
    if (high <= low) return -8;
    uint64_t start = page_down(low), size = page_up(high) - start;
    uint8_t *memory = NULL;
    struct pool *pool = head->type == 2 ? pool_of(start) : NULL;
    if (pool && start + size <= (uint64_t)pool->base + pool->pages * HOST_PAGE) {
        memory = (uint8_t *)start;
        pool_take(pool, (size_t)(start - (uint64_t)pool->base) / HOST_PAGE, size / HOST_PAGE);
    } else if (head->type == 3) memory = pool_alloc(size);
    if (!memory) { /* outside the code memory: something only the first process may still map */
        memory = mmap(head->type == 2 ? (void *)start : NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_ANON | MAP_PRIVATE | (head->type == 2 ? MAP_FIXED | MAP_EXCL : 0), -1, 0);
        if (memory == MAP_FAILED) return -12;
        span_add((uint64_t)memory, size);
    }
    image->bias = (uint64_t)memory - start;
    image->phdr = 0;
    unsigned sites = 0;
    for (int i = 0; i < head->phnum; i++) {
        struct elf_segment *s = &image->segments[i];
        if (s->type == 6) image->phdr = s->vaddr + image->bias;
        if (s->type != 1) continue;
        uint8_t *to = (uint8_t *)(s->vaddr + image->bias);
        if (s->filesz && pread(fd, to, s->filesz, (off_t)s->offset) != (ssize_t)s->filesz) return -5;
        if (s->offset <= head->phoff && head->phoff < s->offset + s->filesz && !image->phdr) image->phdr = s->vaddr + image->bias + (head->phoff - s->offset);
        if (s->flags & 1) sites += patch_file(to, s->filesz, fd, s->offset);
    }
    if (trace) say("[lxrun: loaded at %p, %llu bytes, %u system call sites]\n", (void *)memory, (unsigned long long)size, sites);
    return 0;
}

/* What exec has decided, kept where the last steps can reach it after they have switched to
 * a stack of the runner's own (the program's memory, stacks included, is given back). */
static struct { int fd, loader_fd; struct image program, loader; uint8_t *stack; uint64_t *sp, *aux; char path[PATHN]; } plan;
uint8_t exec_stack[256 * 1024] __attribute__((aligned(64), used));

__attribute__((noreturn, used)) void exec_finish(void)
{
    /* descriptors marked close-on-exec */
    uint64_t t0 = cycles(), t1, t2, t3;
    tables_busy = 0; threads_started = 0; /* this is the only thread; the call that led here took the lock and never returns */
    me()->alt_stack = me()->alt_size = 0;  /* the old program's signal stack is not the new one's */
    for (int fd = 3; fd < 1024 && fd <= fd_high + 64; fd++) {
        if (fd == terminal_fd || fd == dead_fd || fd == say_fd || fd == exit_log || fd == signal_queue || fd == plan.fd || fd == plan.loader_fd) continue;
        int flags = fcntl(fd, F_GETFD), kept_for = -1;
        if (flags < 0 || !(flags & FD_CLOEXEC)) continue;
        for (int i = 0; i <= fd_high && i < 1024 && kept_for < 0; i++) /* the hidden end of a descriptor that stays */
            if (event_peer[i] == fd && (fd_kinds[i] == FD_EVENT || fd_kinds[i] == FD_PTY || fd_kinds[i] == FD_NETLINK) && (fcntl(i, F_GETFD) & FD_CLOEXEC) == 0) kept_for = i;
        if (kept_for >= 0) continue;
        if (fd_kinds[fd] == FD_EVENT || fd_kinds[fd] == FD_PTY || fd_kinds[fd] == FD_NETLINK) peer_release(fd);
        slave_gone(fd);
        close(fd); fd_mark(fd, FD_PLAIN); folder_forget(fd); fd_path_set(fd, NULL);
    }
    for (int lx = 1; lx <= 64; lx++) if (actions[lx].handler > 1) { memset(&actions[lx], 0, sizeof actions[lx]); sync_action(lx); }
    for (int i = 0; i < nregions; i++) free(regions[i].bits);
    nregions = 0;
    nmodules = 0;
    if (signals_read) { signals_read = 0; for (int lx = 1; lx < 32; lx++) sync_action(lx); }
    for (int i = 0; i < nspans; i++) munmap((void *)spans[i].start, spans[i].size);
    nspans = 0;
    for (int i = 0; i < 2; i++) if (pools[i].base) { pool_give(&pools[i], 0, pools[i].pages); pools[i].stubs_next = pools[i].stubs; }
    nsites = 0; sites_jumped = sites_trapped = 0; on_own_stack = 0;
    if (stack_now) munmap(stack_now, STACK_SIZE); /* the arguments were copied to the new one */
    stack_now = plan.stack;
    if (heap) mmap(heap, HEAP_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_FIXED, -1, 0);
    else heap = mmap(NULL, HEAP_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    heap_used = 0;
    if (heap == MAP_FAILED) { say("lxrun: not enough memory\n"); leave_process(127); }
    t1 = cycles();
    placing = plan.path;
    long placed = image_place(plan.fd, &plan.program);
    placing = "(the program's loader)";
    if (!placed && plan.loader_fd >= 0) placed = image_place(plan.loader_fd, &plan.loader);
    placing = NULL;
    if (placed) { say("lxrun: %s: cannot be placed in memory (%ld, PS5 error %d). If its code is larger than the %zu MB kept for code, start lxrun with -m MB\n", plan.path, placed, errno, pool_limit); terminal_end(); leave_process(127); }
    t2 = cycles();
    close(plan.fd);
    if (plan.loader_fd >= 0) close(plan.loader_fd);
    strcpy(exe_path, plan.path);
    uint64_t entry = plan.program.head.entry + plan.program.bias;
    for (uint64_t *a = plan.aux; a[0]; a += 2) {
        if (a[0] == 3) a[1] = plan.program.phdr;
        if (a[0] == 5) a[1] = plan.program.head.phnum;
        if (a[0] == 9) a[1] = entry;
        if (a[0] == 7) a[1] = plan.loader_fd >= 0 ? plan.loader.bias : 0;
    }
    if (plan.loader_fd >= 0) entry = plan.loader.head.entry + plan.loader.bias;
    t3 = cycles();
    if (trace > 1) say("[lxrun: starting %s; system calls: %lu by jump, %lu by trap; million cycles: %llu to clear the old program, %llu to load and go through the new one, %llu after]\n", plan.path,
                       sites_jumped, sites_trapped, (unsigned long long)(t1 - t0) / 1000000, (unsigned long long)(t2 - t1) / 1000000, (unsigned long long)(t3 - t2) / 1000000);
    guest_fs = host_fs;
    __asm__ volatile("mov %%rcx, %%rsp\n xor %%edx, %%edx\n xor %%ebp, %%ebp\n jmp *%%rax" : : "c"(plan.sp), "a"(entry) : "rdx", "memory");
    __builtin_unreachable();
}

/* A program is replaced by one of its threads: the others must never run again, because their
 * memory is about to be given back. There is no ending another thread from outside, but the
 * PS5 can suspend one for good (thr_suspend_ucontext, 632). The caller holds the lock on the
 * tables, so none is stopped half-way through one. */
static int thread_ids[512];
static int threads_stop(void)
{
    int mine = me()->host_tid, stopped[512], count = 0;
    for (int i = 0; i < 512; i++) {
        int tid = thread_ids[i];
        if (!tid || tid == mine) continue;
        long r = sys3(632, tid, 0, 0);
        if (r < 0 && r != -ESRCH) {
            if (trace) say("[lxrun: thread %d cannot be stopped: PS5 error %ld]\n", tid, -r);
            while (count) sys3(633, stopped[--count], 0, 0); /* thr_resume_ucontext */
            return 0;
        }
        if (r >= 0) stopped[count++] = tid;
    }
    memset(thread_ids, 0, sizeof thread_ids);
    thread_count = 1;
    threads_suspended = 1;
    for (int lx = 1; lx < 32; lx++) sync_action(lx); /* from now on no signal may end this process by itself */
    me()->tid = my_pid;
    return 1;
}
static void thread_note(int tid, int there)
{
    for (int i = 0; i < 512; i++) if (there ? __sync_bool_compare_and_swap(&thread_ids[i], 0, tid) : __sync_bool_compare_and_swap(&thread_ids[i], tid, 0)) return;
}
/* Replace the running program. Returns a negative Linux error while the old program is
 * still whole; otherwise does not return. */
static long lx_exec(const char *path, char *const *argv, char *const *envp)
{
    char host[PATHN], seen[PATHN], first[256], *script_argv[3] = {NULL, NULL, NULL};
    int script_args = 0;
    if (!path) return -14;
    if (strlen(path) >= PATHN) return -36;
    strcpy(seen, path);
    plan.fd = plan.loader_fd = -1;
    for (int depth = 0;; depth++) {
        long r = resolve(seen, host, 1, NULL);
        if (r) return r;
        struct stat st;
        if (stat(host, &st) != 0) return -lx_errno(errno);
        if (!S_ISREG(st.st_mode)) return -13;
        int fd = open(host, O_RDONLY);
        if (fd < 0) return -lx_errno(errno);
        ssize_t got = pread(fd, first, sizeof first - 1, 0);
        if (got < 4) { close(fd); return -8; }
        first[got] = 0;
        if (first[0] != '#' || first[1] != '!') { plan.fd = fd; break; }
        close(fd);
        if (depth >= 4 || script_args) return script_args ? -8 : -40; /* a script run by a script is not supported */
        /* "#!interpreter [one argument]": the interpreter runs, given the script's path */
        static char line[256], script[PATHN];
        strcpy(line, first + 2);
        line[strcspn(line, "\n")] = 0;
        char *interpreter = line + strspn(line, " \t");
        char *end = interpreter + strcspn(interpreter, " \t");
        char *argument = *end ? end + 1 + strspn(end + 1, " \t") : end;
        *end = 0;
        size_t tail = strlen(argument);
        while (tail && (argument[tail - 1] == ' ' || argument[tail - 1] == '\t' || argument[tail - 1] == '\r')) argument[--tail] = 0;
        if (!*interpreter) return -8;
        strcpy(script, seen);
        script_argv[0] = interpreter; script_argv[1] = *argument ? argument : NULL; script_argv[2] = script;
        script_args = 1;
        strcpy(seen, interpreter);
    }
    long r = image_check(plan.fd, &plan.program);
    if (!r && !is_top && plan.program.head.type == 2) { /* a forked process cannot map code anywhere else */
        uint64_t low = ~0ull, high = 0;
        for (int i = 0; i < plan.program.head.phnum; i++) {
            struct elf_segment *segment = &plan.program.segments[i];
            if (segment->type != 1) continue;
            if (segment->vaddr < low) low = segment->vaddr;
            if (segment->vaddr + segment->memsz > high) high = segment->vaddr + segment->memsz;
        }
        struct pool *pool = pool_of(page_down(low));
        if (!pool || page_up(high) > (uint64_t)pool->base + pool->pages * HOST_PAGE) r = -8;
    }
    if (!r && plan.program.loader[0]) {
        char loader_host[PATHN];
        r = resolve(plan.program.loader, loader_host, 1, NULL);
        if (!r && (plan.loader_fd = open(loader_host, O_RDONLY)) < 0) r = -lx_errno(errno);
        if (!r) r = image_check(plan.loader_fd, &plan.loader);
        if (!r && plan.loader.head.type != 3) r = -8;
    }
    uint8_t *stack = r ? MAP_FAILED : mmap(NULL, STACK_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    for (int tries = 0; !r && stack == MAP_FAILED && tries < 40; tries++) { /* short of memory: other programs may be about to end */
        struct timespec nap = {0, 50000000};
        nanosleep(&nap, NULL);
        stack = mmap(NULL, STACK_SIZE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    }
    if (!r && stack == MAP_FAILED) { if (exit_log >= 0) { char note[80]; write(exit_log, note, (size_t)snprintf(note, sizeof note, "%d no memory for a stack: PS5 error %d\n", my_pid, errno)); } r = -12; }
    if (r) { close(plan.fd); if (plan.loader_fd >= 0) close(plan.loader_fd); return r; }
    /* The Linux start-up stack: argc, argv, NULL, envp, NULL, auxiliary values; the strings above. */
    int nargs = 0, nenv = 0;
    while (argv && argv[nargs]) nargs++;
    while (envp && envp[nenv]) nenv++;
    int skip = script_args && nargs ? 1 : 0; /* the script's own argv[0] is replaced by its path */
    int extra = script_args ? (script_argv[1] ? 3 : 2) : 0;
    char *top = (char *)stack + STACK_SIZE - 64, *floor = (char *)stack + STACK_SIZE / 2;
#define PUSH(text) ({ size_t n_ = strlen(text) + 1; top -= n_; if (top < floor) { munmap(stack, STACK_SIZE); close(plan.fd); if (plan.loader_fd >= 0) close(plan.loader_fd); return -7; } memcpy(top, (text), n_); (uint64_t)top; })
    uint64_t execfn = PUSH(seen), platform = PUSH("x86_64");
    top -= 16; uint8_t *random_bytes = (uint8_t *)top;
    for (int i = 0; i < 16; i++) random_bytes[i] = (uint8_t)arc4random();
    int total = extra + (nargs - skip);
    if (!total) total = 1;
    uint64_t count = (uint64_t)(1 + total + 1 + nenv + 1 + 2 * 20);
    if ((uint64_t)(top - floor) < count * 8 + (uint64_t)(nargs + nenv) * 8) { munmap(stack, STACK_SIZE); close(plan.fd); if (plan.loader_fd >= 0) close(plan.loader_fd); return -7; }
    uint64_t *strings = malloc(sizeof(uint64_t) * (size_t)(total + nenv + 2));
    if (!strings) { munmap(stack, STACK_SIZE); close(plan.fd); if (plan.loader_fd >= 0) close(plan.loader_fd); return -12; }
    int at = 0;
    if (script_args) { strings[at++] = PUSH(script_argv[0]); if (script_argv[1]) strings[at++] = PUSH(script_argv[1]); strings[at++] = PUSH(script_argv[2]); }
    for (int i = skip; i < nargs; i++) strings[at++] = PUSH(argv[i]);
    if (!at) strings[at++] = PUSH(seen);
    for (int i = 0; i < nenv; i++) strings[at + i] = PUSH(envp[i]);
#undef PUSH
    uint64_t *sp = (uint64_t *)(((uint64_t)top - count * 8) & ~0xful);
    uint64_t *p = sp;
    *p++ = (uint64_t)at;
    for (int i = 0; i < at; i++) *p++ = strings[i];
    *p++ = 0;
    for (int i = 0; i < nenv; i++) *p++ = strings[at + i];
    *p++ = 0;
    free(strings);
    plan.aux = p;
    uint64_t aux[][2] = {{3, 0}, {4, sizeof(struct elf_segment)}, {5, 0}, {6, 4096}, {7, 0}, {8, 0}, {9, 0}, {11, 0}, {12, 0}, {13, 0}, {14, 0},
                         {15, platform}, {16, 0x178bfbff}, {17, 100}, {23, 0}, {25, (uint64_t)random_bytes}, {31, execfn}, {0, 0}};
    for (unsigned i = 0; i < sizeof aux / sizeof *aux; i++) { *p++ = aux[i][0]; *p++ = aux[i][1]; }
    if (thread_count > 1 && (is_top || !process || !threads_stop())) { munmap(stack, STACK_SIZE); close(plan.fd); if (plan.loader_fd >= 0) close(plan.loader_fd); return -11; }
    process_named(seen, sp + 1, at);
    if (process) process->threads = 1;
    plan.stack = stack; plan.sp = sp;
    strcpy(plan.path, seen);
    fflush(NULL);
    __asm__ volatile("lea exec_stack+262080(%%rip), %%rsp\n call exec_finish" : : : "memory");
    __builtin_unreachable();
}

/* ---- sockets ------------------------------------------------------------------------------ */

static int family_in(int lx) { return lx == 10 ? AF_INET6 : lx; }
static int family_out(int bsd) { return bsd == AF_INET6 ? 10 : bsd; }
/* A Linux socket address -> the PS5's (a length byte, then a one-byte family). */
/* A local socket with a name in the file system. The PS5's /data cannot hold one ("not
 * supported"); /system_tmp can. So the socket itself is made there, under a name worked out
 * from the path the program gave, and at that path goes a small file of a mode nothing else
 * uses, shown to programs as a socket. `binding`: 1 to make it, 0 to find it. */
static void socket_place(const char *host, char *real, size_t room)
{
    uint64_t hash = 1469598103934665603ull;
    for (const char *p = host; *p; p++) hash = (hash ^ (uint8_t)*p) * 1099511628211ull;
    mkdir("/system_tmp/lxrun", 0700); /* its own folder: nobody else can put something at a name before it */
    snprintf(real, room, "/system_tmp/lxrun/%016llx", (unsigned long long)hash);
}
static socklen_t address_in_for(const uint8_t *lx, socklen_t size, uint8_t *out, int binding, long *problem)
{
    if (!lx || size < 2) return 0;
    if (size > 128) size = 128;
    memcpy(out, lx, size);
    uint16_t family; memcpy(&family, lx, 2);
    if (family == 1 && size > 3 && lx[2]) { /* a local socket named by a path: the path is the program's */
        char path[110], host[PATHN], real[64];
        struct stat st;
        size_t length = size - 2 < sizeof path - 1 ? size - 2 : sizeof path - 1;
        memcpy(path, lx + 2, length); path[length] = 0;
        if (!strncmp(path, "/system_tmp/lxrun/", 18)) host[0] = 0; /* an address the runner itself handed out (the sender of a datagram, say): as it is */
        else if (root_len) { if (resolve(path, host, 0, NULL) != 0) host[0] = 0; }
        else if (path[0] == '/') snprintf(host, sizeof host, "%s", path);
        else { char here[PATHN]; if (!getcwd(here, sizeof here)) here[0] = 0; snprintf(host, sizeof host, "%s/%s", here, path); }
        if (host[0]) {
            const char *use = host;
            socket_place(host, real, sizeof real);
            if (binding) {
                if (lstat(host, &st) == 0) { if (problem) *problem = -98; return 0; } /* EADDRINUSE: the name is taken */
                int marker = open(host, O_WRONLY | O_CREAT | O_EXCL, 0600);
                if (marker >= 0) { write(marker, real, strlen(real)); fchmod(marker, SOCKET_MODE); close(marker); unlink(real); use = real; }
                else if (problem) { *problem = -lx_errno(errno); return 0; }
            } else if (lstat(host, &st) == 0 && socket_shaped(&st)) use = real;
            size_t use_length = strlen(use);
            if (use_length < 104) {
                memcpy(out + 2, use, use_length + 1);
                out[0] = (uint8_t)(2 + use_length + 1); out[1] = 1;
                return (socklen_t)(2 + use_length + 1);
            }
        }
    }
    out[0] = (uint8_t)size; out[1] = (uint8_t)family_in(family);
    return size;
}
static socklen_t address_in(const uint8_t *lx, socklen_t size, uint8_t *out) { return address_in_for(lx, size, out, 0, NULL); }
/* Removing the stand-in removes the socket kept for it. */
static void socket_unlinked(const char *host) { char real[64]; socket_place(host, real, sizeof real); unlink(real); }
static void socket_forget(const uint8_t *lx, socklen_t size)
{
    char path[110], host[PATHN];
    struct stat st;
    if (!lx || size < 4 || lx[0] != 1 || lx[1] != 0) return;
    size_t length = size - 2 < sizeof path - 1 ? size - 2 : sizeof path - 1;
    memcpy(path, lx + 2, length); path[length] = 0;
    if (root_len ? resolve(path, host, 0, NULL) != 0 : snprintf(host, sizeof host, "%s", path) >= (int)sizeof host) return;
    if (lstat(host, &st) == 0 && socket_shaped(&st)) { unlink(host); socket_unlinked(host); }
}
static void address_out(const uint8_t *bsd, socklen_t size, uint8_t *lx, uint32_t *lx_size)
{
    if (!lx || !lx_size) return;
    uint8_t copy[128];
    if (size > sizeof copy) size = sizeof copy;
    memcpy(copy, bsd, size);
    if (size >= 2) { uint16_t family = (uint16_t)family_out(bsd[1]); memcpy(copy, &family, 2); }
    memcpy(lx, copy, size < *lx_size ? size : *lx_size);
    *lx_size = size;
}
static int message_flags(int lx)
{
    int f = lx & (MSG_OOB | MSG_PEEK | MSG_DONTROUTE);
    if (lx & 0x40) f |= MSG_DONTWAIT; if (lx & 0x100) f |= MSG_WAITALL; if (lx & 0x4000) f |= MSG_NOSIGNAL;
    return f;
}
/* MSG_TRUNC on a receive: Linux answers with the whole length of the datagram, however small
 * the buffer (programs ask this way how much room the next one needs). Found by looking at
 * it without taking it. Returns that length, 0 if the flag is not there, or a -errno. */
__attribute__((noinline)) static long whole_length(int fd, int lx_flags)
{
    int type = 0;
    socklen_t type_size = sizeof type;
    if (!(lx_flags & 0x20)) return 0;
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) != 0 || type == SOCK_STREAM) return 0; /* it means something else on a stream */
    uint8_t *look = malloc(65536);
    if (!look) return -12;
    ssize_t there = recv(fd, look, 65536, MSG_PEEK | (lx_flags & 0x40 ? MSG_DONTWAIT : 0));
    int why = errno;
    free(look);
    return there < 0 ? -lx_errno(why) : (long)there;
}
static int socket_option(int *level, int name)
{
    if (*level == 1) { /* SOL_SOCKET */
        *level = SOL_SOCKET;
        switch (name) {
        case 2: return SO_REUSEADDR; case 3: return SO_TYPE; case 4: return SO_ERROR; case 6: return SO_BROADCAST;
        case 7: return SO_SNDBUF; case 8: return SO_RCVBUF; case 9: return SO_KEEPALIVE; case 13: return SO_LINGER;
        case 15: return SO_REUSEPORT; case 20: return SO_RCVTIMEO; case 21: return SO_SNDTIMEO;
        default: return -1;
        }
    }
    if (*level == 6) return name == 1 ? 1 : -1; /* TCP_NODELAY */
    return -1;
}
struct lx_msghdr { void *name; uint32_t name_size; struct iovec *iov; uint64_t iov_count; void *control; uint64_t control_size; int flags; };
static uint32_t ids[6]; /* the user and group ids the program believes it has (see setresuid) */
/* Netlink, as far as asking "which network interfaces, addresses and routes are there" goes:
 * that is how a Linux program lists them (getifaddrs in every C library, Go, Rust). The
 * descriptor is one end of a pair of datagram sockets; a request written to it is answered
 * by writing Linux's answer into the other end. Two interfaces are shown: the loopback, and
 * "eth0" with the address the console reaches the network from. */
static uint32_t console_address(void)
{
    struct sockaddr_in far = {0}, mine = {0};
    socklen_t size = sizeof mine;
    int probe = socket(AF_INET, SOCK_DGRAM, 0);
    uint32_t found = 0;
    if (probe < 0) return 0;
    far.sin_len = sizeof far; far.sin_family = AF_INET; far.sin_port = 0x3500 /* port 53, in network order */; far.sin_addr.s_addr = 0x01010101;
    if (connect(probe, (void *)&far, sizeof far) == 0 && getsockname(probe, (void *)&mine, &size) == 0) found = mine.sin_addr.s_addr; /* nothing is sent */
    close(probe);
    return found;
}
static size_t nl_attribute(uint8_t *at, uint16_t type, const void *data, size_t size)
{
    uint16_t length = (uint16_t)(4 + size);
    memcpy(at, &length, 2); memcpy(at + 2, &type, 2); memcpy(at + 4, data, size);
    memset(at + 4 + size, 0, (4 - size % 4) % 4);
    return (4 + size + 3) & ~(size_t)3;
}
static size_t nl_finish(uint8_t *message, size_t size, uint16_t type, uint16_t flags, uint32_t sequence)
{
    uint32_t length = (uint32_t)size, pid = (uint32_t)getpid();
    memcpy(message, &length, 4); memcpy(message + 4, &type, 2); memcpy(message + 6, &flags, 2); memcpy(message + 8, &sequence, 4); memcpy(message + 12, &pid, 4);
    return size;
}
static long netlink_request(int fd, const uint8_t *request, size_t size)
{
    uint8_t out[1024];
    int to = event_peer[fd];
    if (to <= 0) return -9;
    for (size_t at = 0; at + 16 <= size;) {
        uint32_t length, sequence; uint16_t type;
        memcpy(&length, request + at, 4); memcpy(&type, request + at + 4, 2); memcpy(&sequence, request + at + 8, 4);
        if (length < 16 || at + length > size) break;
        int family = length > 16 ? request[at + 16] : 0, v4 = family == 0 || family == 2;
        uint32_t address = console_address(), loopback = 0x0100007f /* 127.0.0.1, in network order as the rest */;
        size_t used = 0;
        if (type == 18 && v4) { /* RTM_GETLINK: the interfaces */
            for (int i = 1; i <= 2; i++) {
                uint8_t *m = out + used; size_t n = 16;
                uint32_t flags = i == 1 ? 0x1 | 0x8 | 0x40 | 0x10000 : 0x1 | 0x2 | 0x40 | 0x1000 | 0x10000, mtu = i == 1 ? 65536 : 1500, change = 0;
                uint16_t kind = i == 1 ? 772 : 1; int32_t index = i; uint8_t state = 6, hardware[6] = {0};
                memset(m + n, 0, 16); memcpy(m + n + 2, &kind, 2); memcpy(m + n + 4, &index, 4); memcpy(m + n + 8, &flags, 4); memcpy(m + n + 12, &change, 4); n += 16;
                n += nl_attribute(m + n, 3, i == 1 ? "lo" : "eth0", i == 1 ? 3 : 5); /* IFLA_IFNAME */
                n += nl_attribute(m + n, 1, hardware, 6);                            /* IFLA_ADDRESS */
                n += nl_attribute(m + n, 4, &mtu, 4);                                /* IFLA_MTU */
                n += nl_attribute(m + n, 16, &state, 1);                             /* IFLA_OPERSTATE: up */
                used += nl_finish(m, n, 16, 2, sequence);
            }
        } else if (type == 22 && v4) { /* RTM_GETADDR: their addresses */
            for (int i = 1; i <= 2; i++) {
                if (i == 2 && !address) continue;
                uint8_t *m = out + used; size_t n = 16;
                uint32_t index = (uint32_t)i, one = i == 1 ? loopback : address, broadcast = one | 0xff000000;
                m[n] = 2; m[n + 1] = i == 1 ? 8 : 24; m[n + 2] = 0x80; m[n + 3] = i == 1 ? 254 : 0; memcpy(m + n + 4, &index, 4); n += 8; /* family, prefix, permanent, scope */
                n += nl_attribute(m + n, 1, &one, 4); /* IFA_ADDRESS */
                n += nl_attribute(m + n, 2, &one, 4); /* IFA_LOCAL */
                if (i == 2) n += nl_attribute(m + n, 4, &broadcast, 4);
                n += nl_attribute(m + n, 3, i == 1 ? "lo" : "eth0", i == 1 ? 3 : 5); /* IFA_LABEL */
                used += nl_finish(m, n, 20, 2, sequence);
            }
        } else if (type == 26 && v4 && address) { /* RTM_GETROUTE: the way out, taken to be the first address of the console's network */
            uint8_t *m = out; size_t n = 16;
            uint32_t gateway = (address & 0x00ffffff) | 0x01000000, index = 2, table = 254;
            memset(m + n, 0, 12); m[n] = 2; m[n + 4] = 254; m[n + 5] = 3; m[n + 7] = 1; n += 12; /* family, table main, protocol boot, a unicast route */
            n += nl_attribute(m + n, 5, &gateway, 4); /* RTA_GATEWAY */
            n += nl_attribute(m + n, 4, &index, 4);   /* RTA_OIF */
            n += nl_attribute(m + n, 15, &table, 4);  /* RTA_TABLE */
            used += nl_finish(m, n, 24, 2, sequence);
        } else if (type != 18 && type != 22 && type != 26) { /* anything else: "not supported" */
            int32_t error = -95;
            memcpy(out + 16, &error, 4); memcpy(out + 20, request + at, 16);
            write(to, out, nl_finish(out, 36, 2, 0, sequence));
            at += (length + 3) & ~3u;
            continue;
        }
        if (used) write(to, out, used);
        memset(out + 16, 0, 4);
        write(to, out, nl_finish(out, 20, 3, 2, sequence)); /* NLMSG_DONE */
        at += (length + 3) & ~3u;
    }
    return (long)size;
}
static long netlink_open(int flags)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) != 0) return -lx_errno(errno);
    int hidden = fcntl(pair[1], F_DUPFD, 740);
    close(pair[1]);
    if (hidden < 0) { close(pair[0]); return -24; }
    int fd = settle(pair[0]);
    if (fd >= 1024) { close(fd); close(hidden); return -24; }
    fd_mark(fd, FD_NETLINK); folder_forget(fd); fd_path_set(fd, NULL);
    event_peer[fd] = (int16_t)hidden;
    if (hidden > fd_high) fd_high = hidden;
    fcntl(hidden, F_SETFD, FD_CLOEXEC);
    if (flags & 0x800) fcntl(fd, F_SETFL, O_NONBLOCK);
    if (flags & 0x80000) fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}
static void netlink_name(void *name, uint32_t *size, uint32_t pid)
{
    uint8_t address[12] = {16, 0, 0, 0};
    memcpy(address + 4, &pid, 4);
    if (name && size) { memcpy(name, address, *size < 12 ? *size : 12); *size = 12; }
}
static long lx_socketcall(long n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    uint8_t address[128];
    socklen_t size = sizeof address;
    if (fd_kind((int)a) == FD_NETLINK && n != 41 && n != 53) switch (n) { /* a netlink socket (see netlink_request) */
    case 49: case 42: return 0;                                                   /* bind, connect */
    case 51: netlink_name((void *)b, (uint32_t *)c, (uint32_t)getpid()); return 0; /* getsockname */
    case 52: netlink_name((void *)b, (uint32_t *)c, 0); return 0;
    case 44: return netlink_request((int)a, (const uint8_t *)b, c);                /* sendto */
    case 46: { const struct { void *name; uint32_t name_size; struct iovec *iov; uint64_t iov_count; } *m = (void *)b; long total = 0;
        for (uint64_t i = 0; i < m->iov_count; i++) total += netlink_request((int)a, m->iov[i].iov_base, m->iov[i].iov_len);
        return total; }
    case 54: return 0;                                                            /* setsockopt */
    case 55: if (d && e) { memset((void *)d, 0, *(uint32_t *)e < 4 ? *(uint32_t *)e : 4); } return 0;
    default: break;                                                               /* receiving: as for any socket, and then the sender is named below */
    }
    switch (n) {
    case 41: { /* socket */
        if ((int)a == 16) return (int)c == 0 ? netlink_open((int)b) : -93; /* AF_NETLINK: only the routing kind */
        int fd = settle(socket(family_in((int)a), (int)b & 0xf, (int)c));
        if (fd < 0) return -lx_errno(errno);
        fd_mark(fd, FD_PLAIN);
        if (b & 0x800) fcntl(fd, F_SETFL, O_NONBLOCK);
        if (b & 0x80000) fcntl(fd, F_SETFD, FD_CLOEXEC);
        return fd; }
    case 42: size = address_in((void *)b, (socklen_t)c, address); return result(connect((int)a, (void *)address, size));
    case 49: { long problem = 0;
        size = address_in_for((void *)b, (socklen_t)c, address, 1, &problem);
        if (problem) return problem;
        if (bind((int)a, (void *)address, size) == 0) return 0;
        int why = errno;
        socket_forget((const uint8_t *)b, (socklen_t)c); /* the stand-in made for it goes again */
        return -lx_errno(why); }
    case 50: return result(listen((int)a, (int)b));
    case 43: case 288: { /* accept, accept4 */
        int fd = accept((int)a, (void *)address, &size);
        if (fd < 0) return -lx_errno(errno);
        lock_tables(); fd = settle(fd); fd_mark(fd, FD_PLAIN); unlock_tables();
        if (b) address_out(address, size, (void *)b, (uint32_t *)c);
        if (n == 288 && (d & 0x800)) fcntl(fd, F_SETFL, O_NONBLOCK);
        if (n == 288 && (d & 0x80000)) fcntl(fd, F_SETFD, FD_CLOEXEC);
        return fd; }
    case 44: size = address_in((void *)e, (socklen_t)f, address);
        return result(sendto((int)a, (void *)b, c, message_flags((int)d), size ? (void *)address : NULL, size));
    case 45: {
        long whole = whole_length((int)a, (int)d);
        if (whole < 0) return whole;
        ssize_t got = recvfrom((int)a, (void *)b, c, message_flags((int)d), e ? (void *)address : NULL, e ? &size : NULL);
        if (got < 0) return -lx_errno(errno);
        if (whole > got) got = whole;
        if (e && fd_kind((int)a) == FD_NETLINK) netlink_name((void *)e, (uint32_t *)f, 0); /* from the kernel */
        else if (e) address_out(address, size, (void *)e, (uint32_t *)f);
        return got; }
    case 46: case 47: { /* sendmsg, recvmsg: control data is not passed */
        struct lx_msghdr *m = (void *)b;
        struct msghdr h; memset(&h, 0, sizeof h);
        h.msg_iov = m->iov; h.msg_iovlen = (int)m->iov_count;
        if (n == 46) {
            size = address_in(m->name, m->name_size, address);
            if (size) { h.msg_name = address; h.msg_namelen = size; }
            return result(sendmsg((int)a, &h, message_flags((int)c)));
        }
        if (m->name) { h.msg_name = address; h.msg_namelen = sizeof address; }
        long whole = whole_length((int)a, (int)c);
        if (whole < 0) return whole;
        ssize_t got = recvmsg((int)a, &h, message_flags((int)c));
        if (got < 0) return -lx_errno(errno);
        if (whole > got) { /* cut short: say so, with the sender all the same */
            if (m->name && fd_kind((int)a) == FD_NETLINK) netlink_name(m->name, &m->name_size, 0);
            else if (m->name) address_out(address, h.msg_namelen, m->name, &m->name_size);
            m->flags = 0x20; m->control_size = 0;
            return whole;
        }
        if (m->name && fd_kind((int)a) == FD_NETLINK) netlink_name(m->name, &m->name_size, 0);
        else if (m->name) address_out(address, h.msg_namelen, m->name, &m->name_size);
        m->control_size = 0; m->flags = 0;
        return got; }
    case 307: case 299: { /* sendmmsg, recvmmsg: several messages in one call (a name lookup asks for both address kinds this way) */
        struct { struct lx_msghdr header; uint32_t length, pad; } *messages = (void *)b;
        unsigned count = (unsigned)c > 64 ? 64 : (unsigned)c, done = 0;
        for (; done < count; done++) {
            long one = lx_socketcall(n == 307 ? 46 : 47, a, (uint64_t)&messages[done].header, d & ~0x10000ull, 0, 0, 0);
            if (one < 0) return done ? (long)done : one;
            messages[done].length = (uint32_t)one;
            if (n == 299 && (d & 0x10000)) d |= 0x40; /* MSG_WAITFORONE: the rest only if already there */
        }
        return (long)done; }
    case 48: return result(shutdown((int)a, (int)b));
    case 51: if (getsockname((int)a, (void *)address, &size) != 0) return -lx_errno(errno); address_out(address, size, (void *)b, (uint32_t *)c); return 0;
    case 52: if (getpeername((int)a, (void *)address, &size) != 0) return -lx_errno(errno); address_out(address, size, (void *)b, (uint32_t *)c); return 0;
    case 53: { int pair[2]; if (socketpair(AF_UNIX, (int)b & 0xf, 0, pair) != 0) return -lx_errno(errno);
        for (int i = 0; i < 2; i++) { if (b & 0x800) fcntl(pair[i], F_SETFL, O_NONBLOCK); if (b & 0x80000) fcntl(pair[i], F_SETFD, FD_CLOEXEC); }
        memcpy((void *)d, pair, sizeof pair); return 0; }
    case 54: { int level = (int)b, name = socket_option(&level, (int)c);
        if (name < 0) return 0; /* an option the PS5 has no match for: accepted */
        return result(setsockopt((int)a, level, name, (void *)d, (socklen_t)e)); }
    case 55: { int level = (int)b, name = socket_option(&level, (int)c);
        if ((int)b == 1 && (int)c == 17 && d && e && *(uint32_t *)e >= 12) { /* SO_PEERCRED: who is at the other end of a local socket; here, always this user */
            uint32_t who[3] = {(uint32_t)getpid(), ids[1], ids[4]};
            memcpy((void *)d, who, 12); *(uint32_t *)e = 12; return 0;
        }
        if (name < 0) return -92;
        socklen_t length = *(uint32_t *)e;
        if (getsockopt((int)a, level, name, (void *)d, &length) != 0) return -lx_errno(errno);
        if (name == SO_ERROR && length >= 4) *(int *)d = (int)lx_errno(*(int *)d);
        *(uint32_t *)e = length; return 0; }
    default: return -38;
    }
}

/* ---- system calls ------------------------------------------------------------------------- */

static long wait_status(int status)
{
    if ((status & 0x7f) == 0) return status;
    if ((status & 0x7f) == 0x7f) { int sig = status >> 8 & 0xff; return (sig < 32 && to_linux[sig] ? to_linux[sig] : sig) << 8 | 0x7f; }
    int sig = status & 0x7f;
    return (status & ~0x7f) | (sig < 32 && to_linux[sig] ? to_linux[sig] : sig);
}
/* Waiting for a child. In a forked process a signal would not end the wait (they are held
 * back: see signal_wake), and a shell or a server waiting for its child would not notice
 * Ctrl+C. So there it asks without waiting, and waits on the signal queue in between, which
 * also notes a child's end. */
static long wait_ended(long pid, int *status) /* the status the process left, if it had to be killed to end */
{
    struct process *p = pid > 0 ? process_find((int)pid) : NULL;
    if (p && (p->ended & ENDED) && (*status & 0x7f) == SIGKILL) { *status = p->ended & 0xffff; p->ended = 0; p->pid = 0; return pid | 1l << 32; } /* already Linux's numbers */
    return pid;
}
static long lx_wait(int pid, int *status, int options)
{
    if (!collected_signals || !caught_bsd || (options & WNOHANG)) return wait_ended(sys6(7, pid, (long)status, options, 0, 0, 0), status);
    signal_children = 1;
    for (;;) {
        struct kevent11 got[8];
        struct timespec nap = {1, 0}; /* and once a second in any case: another thread may have taken what the queue had to say */
        if (signal_wake() < 0) return wait_ended(sys6(7, pid, (long)status, options, 0, 0, 0), status);
        long found = sys6(7, pid, (long)status, options | WNOHANG, 0, 0, 0);
        if (found) return wait_ended(found, status);
        if (signal_ready()) return -EINTR;
        sys6(363, signal_queue, 0, 0, (long)got, 8, (long)&nap);
    }
}
static long lx_fcntl(int fd, int command, uint64_t argument)
{
    if (fd >= 0 && fd < 8 && fd_gone[fd]) return -9;
    if ((fd_kind(fd) == FD_TIMER || fd_kind(fd) == FD_SIGNAL) && command == 4) { timers[fd].no_wait = (argument & 0x800) != 0; return 0; } /* F_SETFL: whether reads wait is kept here (a kqueue may not keep it) */
    if ((fd_kind(fd) == FD_TIMER || fd_kind(fd) == FD_SIGNAL) && command == 3) return timers[fd].no_wait ? 0x800 | 2 : 2;
    switch (command) {
    case 0: case 1030: { int made = fcntl(fd, F_DUPFD, (int)argument); /* the PS5 has no one-step close-on-exec form */
        for (int v = (int)argument; made >= 0 && v < 8 && v < made; v++) /* a lower number the program closed, at or above the one asked for */
            if (fd_gone[v] && dup2(made, v) >= 0) { sys3(6, made, 0, 0); made = v; fd_gone[v] = 0; break; }
        if (made >= 0) { fd_mark(made, fd_kind(fd)); folder_forget(made); fd_path_set(made, fd >= 0 && fd < 1024 ? fd_paths[fd] : NULL); if (command == 1030) fcntl(made, F_SETFD, FD_CLOEXEC);
            fd_copy(made, fd); }
        return result(made); }
    case 1: return result(fcntl(fd, F_GETFD));
    case 2: return result(fcntl(fd, F_SETFD, (int)argument & 1));
    case 3: { int flags = fcntl(fd, F_GETFL); return flags < 0 ? -lx_errno(errno) : status_flags_back(flags); }
    case 4: return result(fcntl(fd, F_SETFL, open_flags((int)argument) & (O_APPEND | O_NONBLOCK)));
    case 5: if (argument) *(short *)argument = 2; return 0; /* F_GETLK: nothing holds it */
    case 6: case 7: case 36: case 37: case 38: return 0;    /* locks: granted (one user) */
    default: return -22;
    }
}
/* With -x FILE: every program that ends with a status other than 0 leaves a line there, with
 * the last system calls it made the slow way and their answers (for finding out why). */
static struct { int number; long answer; } recent[12];
static unsigned recent_at;
static void lx_exit(int code)
{
    if (exit_log >= 0 && code) {
        char line[600];
        int size = snprintf(line, sizeof line, "%d %s status %d:", my_pid, exe_path, code);
        for (unsigned i = 0; i < 12 && size < 560; i++) {
            unsigned k = (recent_at + i) % 12;
            if (recent[k].number || recent[k].answer) size += snprintf(line + size, sizeof line - (size_t)size, " %d=%ld", recent[k].number, recent[k].answer);
        }
        line[size++] = '\n';
        write(exit_log, line, (size_t)size);
    }
    slaves_leave();
    if (threads_suspended) process_end((code & 0xff) << 8);
    if (process) process->pid = 0;
    terminal_end();
    set_fs(host_fs);
    fflush(NULL);
    _exit(code);
}
/* ---- /proc (the text is made in procfs.h) */
static long lx_open(int dirfd, const char *path, int flags, int mode);
static const char *proc_link(const char *path);
/* What a PS5 path names, if it is under the root folder's /proc. */
static enum proc_node proc_node(const char *host, int *pid, int *number)
{
    if (!root_len || strncmp(host, root, root_len) != 0 || strncmp(host + root_len, "/proc", 5) != 0) return PROC_NONE;
    enum proc_node node = proc_parse(host + root_len, my_pid, pid, number);
    if (*pid && *pid != my_pid) { struct process *p = process_find(*pid); if (!p || !process_there(p) || node == PROC_FDS || node == PROC_FD) return PROC_NONE; }
    if (node == PROC_FD && (*number >= 700 || fcntl(*number, F_GETFD) < 0)) return PROC_NONE; /* from 700 up they are the runner's own */
    return node;
}
/* The PS5's own record of a process: state, CPU time, memory. */
static void proc_measure(int pid, struct proc_facts *facts)
{
    static uint8_t record[4096];
    int name[4] = {1, 14, 1, pid}; /* KERN_PROC_PID */
    size_t size = sizeof record;
    facts->state = 'S';
    if (sys6(202, (long)name, 4, (long)record, (long)&size, 0, 0) < 0 || size < 467) return;
    uint64_t used, pages;
    memcpy(&pages, record + 264, 8); memcpy(&used, record + 328, 8); /* the places src/platform/system_info.hpp gives */
    facts->state = record[388] == 2 ? 'R' : record[388] == 4 ? 'T' : record[388] == 5 ? 'Z' : 'S';
    facts->used = used / 10000; facts->resident = pages * HOST_PAGE;
}
static void proc_learn(const struct process *p, struct proc_facts *facts)
{
    memset(facts, 0, sizeof *facts);
    facts->pid = p->pid; facts->threads = p->threads > 0 ? p->threads : 1; facts->started = p->started;
    struct process *parent = process_find(p->parent);
    facts->parent = parent && process_there(parent) ? p->parent : p == processes ? 0 : 1;
    facts->group = getpgid(p->pid); facts->session = getsid(p->pid);
    facts->terminal = p->terminal > 0 ? 0x8800 + p->terminal : p->terminal == 0 ? 0x500 : 0;
    facts->foreground = p->terminal >= 0 && terminals ? terminals[p->terminal].foreground : -1;
    memcpy(facts->name, p->name, sizeof facts->name); facts->name[15] = 0;
    memcpy(facts->command, p->command, sizeof facts->command); facts->command_size = p->command_size;
    proc_measure(p->pid, facts);
}
/* A file is written out whole when it is opened, to a file with no name, so that reading
 * from any place in it works. -1000: not something made here, open it as usual. */
static long proc_open(const char *seen_path, const char *host, int flags)
{
    static char text[4096];
    int pid, number;
    enum proc_node node = proc_node(host, &pid, &number);
    if (proc_is_folder(node)) { /* any real folder will do: its entries come from proc_folder */
        char folder[PATHN];
        snprintf(folder, sizeof folder, "%s/proc", root);
        if (flags & 3) return -21;
        long fd = raw(sys6(499, AT_FDCWD, (long)folder, open_flags(flags), 0, 0, 0));
        if (fd >= 0) { fd_mark((int)fd, FD_PLAIN); folder_forget((int)fd); fd_path_set((int)fd, seen_path); fd = settle((int)fd); }
        return fd;
    }
    if (proc_is_link(node)) {
        const char *target = proc_link(seen_path);
        if (flags & 0x20000) return -40;
        if (target && target[0] == '/') { char copy[PATHN]; snprintf(copy, sizeof copy, "%s", target); return lx_open(-100, copy, flags, 0); }
        if (node != PROC_FD) return -2;
        int made = dup(number); /* a pipe or a socket: the same one again */
        if (made < 0) return -lx_errno(errno);
        fd_mark(made, fd_kind(number)); fd_copy(made, number); folder_forget(made); fd_path_set(made, NULL);
        return settle(made);
    }
    if (flags & 3) return -13;
    struct proc_facts facts;
    struct proc_system system = {0};
    struct process *p = pid ? process_find(pid) : NULL;
    if (p) proc_learn(p, &facts);
    system.uptime = hundredths(); system.total = 8ull << 30; system.available = 4ull << 30; system.now = time(NULL);
    if (node == PROC_LOADAVG || node == PROC_SYSTEM) for (int i = 0; processes && i < PROCESSES; i++) {
        if (!process_there(&processes[i])) continue;
        struct proc_facts one;
        proc_learn(&processes[i], &one);
        system.processes++; system.running += one.state == 'R'; system.used += one.used;
    }
    size_t size = proc_text(node, p ? &facts : NULL, &system, text, sizeof text);
    static unsigned made_so_far;
    char name[80];
    mkdir("/system_tmp/lxrun", 0700);
    snprintf(name, sizeof name, "/system_tmp/lxrun/proc-%d-%u", my_pid, made_so_far++);
    int fd = open(name, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -lx_errno(errno);
    unlink(name);
    if (write(fd, text, size) != (ssize_t)size || lseek(fd, 0, SEEK_SET) != 0) { close(fd); return -5; }
    fd_mark(fd, FD_PLAIN); folder_forget(fd); fd_path_set(fd, seen_path);
    if (flags & 0x80000) fcntl(fd, F_SETFD, FD_CLOEXEC);
    return settle(fd);
}
static int proc_folder(const char *path, uint8_t *out, size_t room)
{
    char host[PATHN], number[16];
    int pid, unused;
    size_t used = 0;
    if (snprintf(host, sizeof host, "%s%s", root, path) >= (int)sizeof host) return 0;
    enum proc_node node = proc_node(host, &pid, &unused);
    const char *names = node == PROC_ROOT ? proc_root_names : node == PROC_PROCESS ? proc_process_names : node == PROC_SYS_KERNEL ? proc_kernel_names : node == PROC_SYS ? "kernel\0" : "";
    for (const char *name = names; *name; name += strlen(name) + 1) used += proc_entry(out + used, room - used, name, node == PROC_SYS ? DT_DIR : DT_UNKNOWN);
    if (node == PROC_ROOT) {
        used += proc_entry(out + used, room - used, "self", DT_DIR); used += proc_entry(out + used, room - used, "sys", DT_DIR);
        for (int i = 0; processes && i < PROCESSES; i++) if (process_there(&processes[i])) { snprintf(number, sizeof number, "%d", processes[i].pid); used += proc_entry(out + used, room - used, number, DT_DIR); }
    }
    if (node == PROC_PROCESS && pid == my_pid) used += proc_entry(out + used, room - used, "fd", DT_DIR);
    if (node == PROC_FDS) for (int fd = 0; fd < 700 && fd <= fd_high; fd++) if (!(fd < 8 && fd_gone[fd]) && fcntl(fd, F_GETFD) >= 0) { snprintf(number, sizeof number, "%d", fd); used += proc_entry(out + used, room - used, number, DT_LNK); }
    return (int)used;
}
static void proc_stat(struct lx_stat *out, enum proc_node node, int pid)
{
    memset(out, 0, sizeof *out);
    out->mode = proc_is_folder(node) ? 040555 : proc_is_link(node) ? 0120777 : 0100444;
    out->nlink = 1; out->blksize = 4096; out->dev = 4; out->ino = 5000 + (uint64_t)pid * 64 + (uint64_t)node;
}
static long lx_open(int dirfd, const char *path, int flags, int mode)
{
    char host[PATHN];
    int use;
    int kind = device_kind(path);
    if (kind == FD_PTY) return pty_open(flags);
    if (kind == FD_TERMINAL) {
        int number = pts_number(path);
        if (number) return pty_slave_open(number, flags);
        if (my_terminal > 0) return pty_slave_open(my_terminal, flags | 0x100);
        if (!terminal || my_terminal < 0) return -6;
        int fd = settle(dup(terminal_fd));
        if (fd >= 0) { fd_mark(fd, FD_TERMINAL); if (fd < 1024) fd_term[fd] = 0; }
        return result(fd);
    }
    if (kind != FD_PLAIN) {
        int ends[2];
        if (pipe(ends) != 0) return -lx_errno(errno);
        close(ends[1]);
        ends[0] = settle(ends[0]);
        fd_mark(ends[0], kind); folder_forget(ends[0]); fd_path_set(ends[0], NULL);
        if (flags & 0x80000) fcntl(ends[0], F_SETFD, FD_CLOEXEC);
        return ends[0];
    }
    char seen[PATHN];
    long r;
    if (root_len) { /* always from "/", so the path can be kept with the descriptor */
        char whole[PATHN];
        const char *from = path;
        if (!path) return -14;
        if (path[0] != '/' && dirfd != -100) {
            if (dirfd < 0 || dirfd >= 1024 || !fd_paths[dirfd]) return -9;
            if (snprintf(whole, sizeof whole, "%s/%s", fd_paths[dirfd], path) >= (int)sizeof whole) return -36;
            from = whole;
        }
        r = resolve(from, host, !(flags & 0x20000), seen);
        if (r) return r;
        if (proc_node(host, &(int){0}, &(int){0}) > PROC_NONE) { long made = proc_open(seen, host, flags); if (made != -1000) return made; }
        if (flags & 0x20000) { struct stat st; if (lstat(host, &st) == 0 && link_shaped(&st)) return flags & 0x200000 ? -22 : -40; } /* O_NOFOLLOW on a link */
        use = AT_FDCWD;
    } else {
        r = at_path(dirfd, path, host, !(flags & 0x20000), &use);
        if (r) return r;
    }
    if (flags & 0x40) mode |= 0600; /* the program believes it is root, who can always read and write its files */
    long fd = raw(sys6(499, use, (long)host, open_flags(flags), mode, 0, 0));
    if (fd >= 0) { fd_mark((int)fd, FD_PLAIN); folder_forget((int)fd); fd_path_set((int)fd, root_len ? seen : NULL); fd = settle((int)fd); }
    return fd;
}
/* The links under /proc that say what a process is and what its descriptors are (there is no
 * /proc; these few are asked for by name: a C library finds a terminal's name this way). */
static const char *proc_link_fd(const char *path);
static const char *proc_link(const char *path)
{
    static char name[PATHN];
    if (!path) return NULL;
    if (!strcmp(path, "/proc/self/exe")) return exe_path;
    if (root_len && !strncmp(path, "/proc/", 6)) {
        int pid, number;
        enum proc_node node = proc_parse(path, my_pid, &pid, &number);
        if (!strcmp(path, "/proc/self")) { snprintf(name, sizeof name, "%d", my_pid); return name; }
        struct process *p = pid ? process_find(pid) : NULL;
        if (p && !process_there(p)) p = NULL;
        if (node == PROC_EXE) return pid == my_pid ? exe_path : p ? p->exe : NULL;
        if (node == PROC_CWD) return pid == my_pid ? gcwd : NULL;
        if (node == PROC_TOP) return p ? "/" : NULL;
        if (node == PROC_FD && pid == my_pid) { char own[64]; snprintf(own, sizeof own, "/proc/self/fd/%d", number); return proc_link_fd(own); }
        if (node != PROC_NONE) return NULL;
    }
    return proc_link_fd(path);
}
static const char *proc_link_fd(const char *path)
{
    static char name[PATHN];
    if (strncmp(path, "/proc/self/fd/", 14) != 0 && strncmp(path, "/dev/fd/", 8) != 0) return NULL;
    int fd = atoi(strrchr(path, '/') + 1);
    if (fd < 0 || fd >= 1024 || fcntl(fd, F_GETFD) < 0) return NULL;
    if (fd_kinds[fd] == FD_TERMINAL) { if (fd_term[fd]) snprintf(name, sizeof name, "/dev/pts/%d", fd_term[fd]); else strcpy(name, "/dev/tty"); return name; }
    if (fd_kinds[fd] == FD_PTY) return "/dev/ptmx";
    if (fd_kinds[fd] == FD_NULL) return "/dev/null";
    return fd_paths[fd];
}
static void device_stat(struct lx_stat *out, int kind);
static void pts_stat(struct lx_stat *out, int number)
{
    device_stat(out, FD_TERMINAL);
    out->rdev = 0x8800 + (uint64_t)number; out->ino = 200 + (uint64_t)number; out->mode = 020620;
}
static void device_stat(struct lx_stat *out, int kind)
{
    static const uint16_t numbers[] = {0, 0x500, 0x502, 0, 0, 0, 0x103, 0x105, 0x109}; /* tty 5:0, ptmx 5:2, (a timer), (netlink), (signals), null 1:3, zero 1:5, urandom 1:9 */
    memset(out, 0, sizeof *out);
    out->mode = 020666; out->nlink = 1; out->rdev = kind < 9 ? numbers[kind] : 0; out->ino = 100 + (uint64_t)kind; out->blksize = 4096; out->dev = 5;
}
static long lx_stat_at(int dirfd, const char *path, struct lx_stat *out, int flags)
{
    char host[PATHN];
    struct stat st;
    int use;
    if (device_kind(path) != FD_PLAIN) {
        device_stat(out, device_kind(path));
        if (pts_number(path)) { /* /dev/pts/N: there while its master is */
            if (!terminals || !terminals[pts_number(path)].used) return -2;
            pts_stat(out, pts_number(path));
        }
        return 0;
    }
    if (path && !path[0]) { /* AT_EMPTY_PATH */
        if (dirfd == -100) return -2;
        if (fd_kind(dirfd) != FD_PLAIN) { if (fd_kind(dirfd) == FD_TERMINAL && fd_term[dirfd]) pts_stat(out, fd_term[dirfd]); else device_stat(out, fd_kind(dirfd)); return 0; }
        if (fstat(dirfd, &st) != 0) return -lx_errno(errno);
    } else {
        long r = at_path(dirfd, path, host, !(flags & 0x100), &use);
        if (r) return r;
        { int pid, number; enum proc_node node = proc_node(host, &pid, &number);
          if (node != PROC_NONE && proc_is_link(node) && !(flags & 0x100)) { const char *target = proc_link(host + root_len);
              if (target && target[0] == '/') { char copy[PATHN]; snprintf(copy, sizeof copy, "%s", target); return lx_stat_at(-100, copy, out, flags); }
              if (node == PROC_FD) return lx_stat_at(number, "", out, 0x1000); }
          else if (node != PROC_NONE) { proc_stat(out, node, pid); return 0; }
          if (node != PROC_NONE) { proc_stat(out, node, pid); return 0; } }
        r = sys6(493, use, (long)host, (long)&st, flags & 0x100 ? AT_SYMLINK_NOFOLLOW : 0, 0, 0);
        if (r < 0) return raw(r);
    }
    put_stat(out, &st);
    return 0;
}
/* Two paths: (olddirfd, old) and (newdirfd, new), neither following a final link. */
static long two_paths(long number, int fd1, const char *one, int fd2, const char *two, long extra)
{
    char host1[PATHN], host2[PATHN];
    int use1, use2;
    long r = at_path(fd1, one, host1, 0, &use1);
    if (!r) r = at_path(fd2, two, host2, 0, &use2);
    if (r) return r;
    if (number == 501 && use1 == AT_FDCWD && use2 == AT_FDCWD) return result(rename(host1, host2));
    return raw(sys6(number, use1, (long)host1, use2, (long)host2, extra, 0));
}
#define ONE_PATH(follow) do { long r_ = at_path(dirfd, path, host, (follow), &use); if (r_) return r_; } while (0)

/* May the program use this file? It believes it is root, so: yes if it is there, except
 * running something that nobody may run. (The PS5's own answer would be for the user the
 * process really is.) */
static long root_access(int dirfd, const char *host, int mode)
{
    struct stat st;
    int pid, number;
    if (proc_node(host, &pid, &number) != PROC_NONE) return mode & 2 ? -13 : 0;
    long r = sys6(493, dirfd, (long)host, (long)&st, 0, 0, 0);
    if (r < 0) return raw(r);
    if ((mode & 1) && S_ISREG(st.st_mode) && !(st.st_mode & 0111)) return -13;
    return 0;
}
/* An event descriptor (eventfd): a count that writers add to and a reader takes, and that can
 * be waited on. The PS5 has none; here it is the reading end of a pipe, each write to it
 * goes into the pipe as one eight-byte number, and a read takes all that are there. */
/* epoll, on the PS5's kqueue: one kqueue per epoll descriptor, a read and a write filter per
 * watched descriptor (switched on or off as asked), the program's 64 bits of data kept with
 * each. A kqueue is not handed down to a forked process, as an epoll descriptor would be. */
struct lx_epoll_event { uint32_t events; uint64_t data; } __attribute__((packed));
static long lx_kqueue(int cloexec, int kind)
{
    long made = sys3(362, 0, 0, 0);
    if (made < 0) return -lx_errno((int)-made);
    int fd = settle((int)made);
    if (fd >= 1024) { close(fd); return -24; }
    fd_mark(fd, kind); folder_forget(fd); fd_path_set(fd, NULL); event_peer[fd] = 0;
    if (cloexec) fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
}
static long lx_epoll_ctl(int epfd, int op, int fd, const struct lx_epoll_event *event)
{
    struct kevent11 change;
    struct stat st;
    if (op == 2) { /* EPOLL_CTL_DEL */
        long gone = -2;
        for (int filter = -1; filter >= -2; filter--) {
            change = (struct kevent11){(uint64_t)fd, (int16_t)filter, 0x0002, 0, 0, 0};
            if (sys6(363, epfd, (long)&change, 1, 0, 0, 0) >= 0) gone = 0;
        }
        return gone;
    }
    if ((op != 1 && op != 3) || !event) return -22;
    if (fstat(fd, &st) != 0) return -9;
    if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) return -1; /* EPERM, as Linux says for a file */
    long failed = 0;
    if (op == 3) for (int filter = -1; filter >= -2; filter--) { /* EPOLL_CTL_MOD: taken out and put back, so that every setting is the new one */
        change = (struct kevent11){(uint64_t)fd, (int16_t)filter, 0x0002, 0, 0, 0};
        sys6(363, epfd, (long)&change, 1, 0, 0, 0);
    }
    if (fd >= 0 && fd < 1024) once[fd] = (event->events & 0x40000000u) != 0; /* EPOLLONESHOT: see lx_epoll_wait */
    for (int filter = -1; filter >= -2; filter--) {
        int wanted = event->events & (filter == -1 ? 0x1 | 0x2000 : 0x4); /* EPOLLIN, EPOLLRDHUP; EPOLLOUT */
        uint16_t flags = 0x0001 | (wanted ? 0x0004 : 0x0008); /* EV_ADD, EV_ENABLE or EV_DISABLE */
        if (event->events & 0x80000000u) flags |= 0x0020;     /* EPOLLET: EV_CLEAR */
        change = (struct kevent11){(uint64_t)fd, (int16_t)filter, flags, 0, 0, event->data};
        long r = sys6(363, epfd, (long)&change, 1, 0, 0, 0);
        if (r < 0 && wanted) failed = -lx_errno((int)-r);
    }
    return failed;
}
static uint64_t now_ns(int realtime);
static long lx_epoll_wait(int epfd, struct lx_epoll_event *out, int room, long timeout_ms)
{
    uint64_t began = now_ns(0);
    struct kevent11 got[64];
    struct timespec wait = {timeout_ms / 1000, (timeout_ms % 1000) * 1000000};
    static uint16_t watching[1024]; /* per epoll descriptor: the signal queue it watches, plus one */
    int signals = signal_wake(), interrupted = 0;
    if (room <= 0) return -22;
    if (signals >= 0 && epfd >= 0 && epfd < 1024 && watching[epfd] != signals + 1) {
        struct kevent11 change = {(uint64_t)signals, -1, 0x0001, 0, 0, 0x7369676e616c7321ull};
        if (sys6(363, epfd, (long)&change, 1, 0, 0, 0) >= 0) watching[epfd] = (uint16_t)(signals + 1);
    }
    long count = sys6(363, epfd, 0, 0, (long)got, room > 64 ? 64 : room, timeout_ms < 0 ? 0 : (long)&wait);
    if (count < 0) return -lx_errno((int)-count);
    int made = 0;
    for (long i = 0; i < count; i++) {
        if (signals >= 0 && got[i].ident == (uint64_t)signals && got[i].filter == -1 && got[i].udata == 0x7369676e616c7321ull) { interrupted = 1; continue; } /* not the program's: a signal was sent */
        uint32_t events = got[i].filter == -1 ? 0x1 : 0x4;
        if (got[i].flags & 0x8000) events |= got[i].filter == -1 ? 0x2000 | (got[i].data == 0 ? 0x10 : 0) : 0x10 | 0x8; /* EV_EOF: the other end is gone */
        if (got[i].flags & 0x4000) events |= 0x8;                                                                    /* EV_ERROR */
        if (got[i].ident < 1024 && once[got[i].ident]) for (int filter = -1; filter >= -2; filter--) { /* one-shot: nothing more for this descriptor, reading or writing, until it is set again */
            struct kevent11 off = {got[i].ident, (int16_t)filter, 0x0008, 0, 0, 0};
            sys6(363, epfd, (long)&off, 1, 0, 0, 0);
        }
        int same = -1;
        for (int k = 0; k < made && same < 0; k++) if (out[k].data == got[i].udata) same = k; /* read and write of one descriptor: one answer */
        if (same >= 0) out[same].events |= events;
        else { out[made].events = events; out[made].data = got[i].udata; made++; }
    }
    if (interrupted && signal_woke() && !made && !signal_ready()) { /* one the program holds back: not its business yet */
        if (timeout_ms < 0) return lx_epoll_wait(epfd, out, room, timeout_ms);
        uint64_t gone = (now_ns(0) - began) / 1000000;
        return lx_epoll_wait(epfd, out, room, (uint64_t)timeout_ms > gone ? timeout_ms - (long)gone : 0);
    }
    if (interrupted && !made) return -4; /* nothing else to report: "interrupted", and the signal is seen to on the way out */
    return made;
}
/* A timer descriptor (timerfd): a kqueue holding one timer. Reading it gives how many times
 * the timer went off since the last read. */
static uint64_t now_ns(int realtime) { struct timespec t; clock_gettime(realtime ? CLOCK_REALTIME : CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static long lx_timer_set(int fd, int flags, const int64_t *want, int64_t *old)
{
    if (fd_kind(fd) != FD_TIMER) return -22;
    uint64_t now = now_ns(0), every = 0, first = 0;
    if (want) { /* read before `old` is written: a program may pass the same place for both */
        if ((uint64_t)want[0] > 100000000000ull || (uint64_t)want[2] > 100000000000ull || (uint64_t)want[1] > 999999999 || (uint64_t)want[3] > 999999999) return -22;
        every = (uint64_t)want[0] * 1000000000ull + (uint64_t)want[1]; first = (uint64_t)want[2] * 1000000000ull + (uint64_t)want[3];
    }
    if (old) { uint64_t left = timers[fd].next_ns > now ? timers[fd].next_ns - now : 0;
        old[0] = (int64_t)(timers[fd].every_ns / 1000000000); old[1] = (int64_t)(timers[fd].every_ns % 1000000000); old[2] = (int64_t)(left / 1000000000); old[3] = (int64_t)(left % 1000000000); }
    if (!want) return 0;
    struct kevent11 change = {1, -7, 0x0002, 0, 0, 0}; /* EVFILT_TIMER, EV_DELETE */
    sys6(363, fd, (long)&change, 1, 0, 0, 0);
    timers[fd].every_ns = timers[fd].next_ns = 0;
    if (!first) return 0;
    if (flags & 1) { uint64_t clock = now_ns(timers[fd].realtime); first = first > clock ? first - clock : 1; } /* TFD_TIMER_ABSTIME: a time on the timer's own clock */
    /* one shot first; a repeating timer is set again at each read (the first wait and the period may differ) */
    change = (struct kevent11){1, -7, 0x0001 | 0x0010, 0, (int64_t)((first + 999999) / 1000000), 0};
    long r = sys6(363, fd, (long)&change, 1, 0, 0, 0);
    if (r < 0) return -lx_errno((int)-r);
    timers[fd].every_ns = every; timers[fd].next_ns = now + first;
    return 0;
}
static long lx_timer_read(int fd, uint8_t *bytes, size_t size)
{
    struct kevent11 got;
    struct timespec none = {0, 0};
    if (size < 8) return -22;
    long count = sys6(363, fd, 0, 0, (long)&got, 1, timers[fd].no_wait ? (long)&none : 0);
    if (count < 0) return -lx_errno((int)-count);
    if (count == 0) return -11;
    uint64_t times = 1, now = now_ns(0);
    if (timers[fd].every_ns) { /* a repeating one: count the periods gone by, and set the next */
        if (now > timers[fd].next_ns) times += (now - timers[fd].next_ns) / timers[fd].every_ns;
        timers[fd].next_ns += times * timers[fd].every_ns;
        uint64_t left = timers[fd].next_ns > now ? timers[fd].next_ns - now : 1;
        struct kevent11 change = {1, -7, 0x0001 | 0x0010, 0, (int64_t)((left + 999999) / 1000000), 0};
        sys6(363, fd, (long)&change, 1, 0, 0, 0);
    } else timers[fd].next_ns = 0;
    memcpy(bytes, &times, 8);
    return 8;
}
/* A signal descriptor (signalfd): a kqueue that notes when one of its signals is sent, which
 * makes it readable. The signals themselves are held back by the program and taken here. */
static uint64_t signal_sets[1024];
static long lx_signal_make(int fd, uint64_t set, int flags)
{
    set &= ~((1ull << 8) | (1ull << 18));
    if (fd == -1) {
        long made = lx_kqueue(flags & 0x80000, FD_SIGNAL);
        if (made < 0) return made;
        fd = (int)made;
        timers[fd].no_wait = (flags & 0x800) != 0;
        signal_sets[fd] = 0;
    } else if (fd_kind(fd) != FD_SIGNAL) return -22;
    for (int lx = 1; lx < 32; lx++) {
        uint64_t bit = 1ull << (lx - 1);
        if (!to_bsd[lx] || ours(to_bsd[lx]) || !((set ^ signal_sets[fd]) & bit)) continue;
        struct kevent11 change = {to_bsd[lx], -6, set & bit ? 0x0001 : 0x0002, 0, 0, 0};
        sys6(363, fd, (long)&change, 1, 0, 0, 0);
        if ((set & bit) && !(signals_read & bit)) { signals_read |= bit; sync_action(lx); }
    }
    signal_sets[fd] = set;
    struct kevent11 nudge = {1, -11, 0x0001 | 0x0020, 0x01000000, 0, 0}; /* EVFILT_USER, triggered: one may be waiting already */
    sys6(363, fd, (long)&nudge, 1, 0, 0, 0);
    return fd;
}
static int signal_take(uint64_t set, uint8_t *info) /* one that has arrived, described as Linux does (128 bytes); 0 if none */
{
    uint32_t want[4];
    uint8_t theirs[128] = {0};
    struct timespec none = {0, 0};
    plain_mask(set, want);
    long got = want[0] ? sys6(345, (long)want, (long)theirs, (long)&none, 0, 0, 0) : 0;
    int lx = got > 0 && got < 32 ? to_linux[got] : 0;
    if (!lx) { uint64_t kept = waiting & set; if (!kept) return 0; lx = __builtin_ctzll(kept) + 1; } /* already collected (see collect) */
    waiting &= ~(1ull << (lx - 1));
    memset(info, 0, 128);
    memcpy(info, &lx, 4);
    if (got > 0) { memcpy(info + 8, theirs + 8, 4); memcpy(info + 12, theirs + 12, 4); memcpy(info + 40, theirs + 20, 4); } /* code, sender, status */
    return lx;
}
static long lx_signal_read(int fd, uint8_t *bytes, size_t size)
{
    if (size < 128) return -22;
    for (;;) {
        struct kevent11 got[32];
        struct timespec none = {0, 0};
        size_t used = 0;
        sys6(363, fd, 0, 0, (long)got, 32, (long)&none); /* what it noted so far is seen to now */
        while (used + 128 <= size && signal_take(signal_sets[fd], bytes + used)) used += 128;
        if (used) {
            struct kevent11 nudge = {1, -11, 0x0001 | 0x0020, 0x01000000, 0, 0};
            if (used + 128 > size) sys6(363, fd, (long)&nudge, 1, 0, 0, 0); /* there may be more: still readable */
            return (long)used;
        }
        if (timers[fd].no_wait) return -11;
        long r = sys6(363, fd, 0, 0, (long)got, 32, 0);
        if (r < 0) return -lx_errno((int)-r);
    }
}
/* poll, and select on top of it. Two event bits mean something else on the PS5. A signal the
 * program handles ends the wait (see signal_wake); one it holds back does not. */
static long lx_poll(struct pollfd *fds, uint64_t count, int wait)
{
    struct pollfd all[1025]; /* not shared: several threads may be here at once */
    uint64_t until = wait > 0 ? now_ns(0) + (uint64_t)wait * 1000000 : 0;
    if (count > 1024) return -22;
    for (;;) {
        int signals = signal_wake();
        for (uint64_t i = 0; i < count; i++) { all[i] = fds[i]; all[i].revents = 0; all[i].events = (short)((fds[i].events & 0x00ff) | (fds[i].events & 0x100 ? POLLOUT : 0)); } /* POLLWRNORM as POLLOUT; POLLRDHUP not asked */
        if (signals >= 0) { if (signal_ready()) return -4; all[count] = (struct pollfd){signals, POLLIN, 0}; }
        int ready = poll(all, (nfds_t)count + (signals >= 0), wait);
        if (ready < 0) return -lx_errno(errno);
        if (ready > 0 && signals >= 0 && all[count].revents) {
            ready--;
            if (signal_woke() && !ready) {
                if (signal_ready()) return -4;
                if (wait > 0) { uint64_t now = now_ns(0); wait = until > now ? (int)((until - now + 999999) / 1000000) : 0; }
                if (wait) continue;
            }
        }
        for (uint64_t i = 0; i < count; i++) { fds[i].revents = all[i].revents; if ((fds[i].events & 0x100) && (all[i].revents & POLLOUT)) fds[i].revents |= 0x100; }
        return ready;
    }
}
static long lx_select(int count, uint64_t *reads, uint64_t *writes, uint64_t *others, int wait)
{
    struct pollfd fds[1024];
    int used = 0;
    long ready = 0;
    if (count < 0) return -22;
    if (count > 1024) count = 1024;
#define IN(set, fd) ((set) && ((set)[(fd) / 64] >> ((fd) % 64) & 1))
    for (int fd = 0; fd < count; fd++) {
        int events = (IN(reads, fd) ? POLLIN : 0) | (IN(writes, fd) ? POLLOUT : 0) | (IN(others, fd) ? POLLPRI : 0);
        if (events) fds[used++] = (struct pollfd){fd, (short)events, 0};
        if (events && IN(writes, fd) && fd_kind(fd) >= FD_NULL && fd_kind(fd) != FD_EVENT) wait = 0; /* always ready to be written to */
    }
#undef IN
    long r = lx_poll(fds, (uint64_t)used, wait);
    if (r < 0) return r;
    for (int i = 0; i < used; i++) if (fds[i].revents & POLLNVAL) return -9;
    int words = (count + 63) / 64;
    uint64_t *sets[3] = {reads, writes, others};
    for (int i = 0; i < used; i++) if (fd_kind(fds[i].fd) >= FD_NULL && fd_kind(fds[i].fd) != FD_EVENT) fds[i].revents |= fds[i].events & (POLLIN | POLLOUT);
    static const short means[3] = {POLLIN | POLLHUP | POLLERR, POLLOUT | POLLERR, POLLPRI}, asks[3] = {POLLIN, POLLOUT, POLLPRI};
    for (int k = 0; k < 3; k++) if (sets[k]) {
        memset(sets[k], 0, (size_t)words * 8);
        for (int i = 0; i < used; i++) if ((fds[i].events & asks[k]) && (fds[i].revents & means[k])) { sets[k][fds[i].fd / 64] |= 1ull << (fds[i].fd % 64); ready++; }
    }
    return ready;
}
static int wait_ms(int64_t seconds, int64_t rest, int64_t per_ms) /* rounded up: a short wait is still a wait */
{
    if (seconds < 0 || rest < 0) return 0;
    if (seconds > 2000000) return 2000000000;
    return (int)(seconds * 1000 + (rest + per_ms - 1) / per_ms);
}
static long lx_event_make(int flags)
{
    int ends[2];
    if (pipe(ends) != 0) return -lx_errno(errno);
    int hidden = fcntl(ends[1], F_DUPFD, 700);
    close(ends[1]);
    if (hidden < 0) { close(ends[0]); return -24; }
    int fd = settle(ends[0]);
    if (fd >= 1024) { close(fd); close(hidden); return -24; }
    fd_mark(fd, FD_EVENT); folder_forget(fd); fd_path_set(fd, NULL);
    event_peer[fd] = (int16_t)hidden;
    if (hidden > fd_high) fd_high = hidden; /* so that exec sees it */
    if (flags & 0x800) fcntl(fd, F_SETFL, O_NONBLOCK);
    if (flags & 0x80000) { fcntl(fd, F_SETFD, FD_CLOEXEC); fcntl(hidden, F_SETFD, FD_CLOEXEC); }
    return fd;
}
static long lx_event_write(int fd, const uint8_t *bytes, size_t size)
{
    if (size < 8) return -22;
    return write(event_peer[fd], bytes, 8) == 8 ? 8 : -lx_errno(errno);
}
static long lx_event_read(int fd, uint8_t *bytes, size_t size)
{
    uint64_t total = 0, one;
    if (size < 8) return -22;
    ssize_t got = read(fd, &one, 8); /* waits, unless the descriptor was made not to */
    if (got != 8) return got < 0 ? -lx_errno(errno) : -11;
    total = one;
    for (int waiting_bytes = 0; ioctl(fd, FIONREAD, &waiting_bytes) == 0 && waiting_bytes >= 8;) { if (read(fd, &one, 8) != 8) break; total += one; }
    memcpy(bytes, &total, 8);
    return 8;
}
static long lx_read(int fd, uint8_t *bytes, size_t size)
{
    switch (fd_kind(fd)) {
    case FD_EVENT: return lx_event_read(fd, bytes, size);
    case FD_TIMER: return lx_timer_read(fd, bytes, size);
    case FD_SIGNAL: return lx_signal_read(fd, bytes, size);
    case FD_NULL: return 0;
    case FD_ZERO: memset(bytes, 0, size); return (long)size;
    case FD_RANDOM: for (size_t i = 0; i < size; i++) bytes[i] = (uint8_t)arc4random(); return (long)size;
    case FD_TERMINAL: if (term_of(fd)) return terminal_read(fd, bytes, size); /* fall through */
    default: return result(read(fd, bytes, size));
    }
}
/* futex: wait on, or wake waiters on, a number in memory. The PS5's own form of this is
 * _umtx_op (454): wait while the number is still the one given (11, or 15 for memory not
 * shared with other processes), wake (3, or 16). */
static long lx_futex(uint64_t address, int operation, uint64_t value, uint64_t timeout, uint64_t address2, uint64_t value3)
{
    int what = operation & 0x7f, private_memory = operation & 128;
    if (what == 0 || what == 9) { /* FUTEX_WAIT, FUTEX_WAIT_BITSET */
        struct timespec wait, *limit = NULL;
        if (*(volatile int *)address != (int)value) return -11;
        if (timeout) {
            wait.tv_sec = ((const int64_t *)timeout)[0]; wait.tv_nsec = ((const int64_t *)timeout)[1];
            if (what == 9) { /* until a time, not for a time */
                struct timespec now;
                clock_gettime(operation & 256 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &now);
                wait.tv_sec -= now.tv_sec; wait.tv_nsec -= now.tv_nsec;
                if (wait.tv_nsec < 0) { wait.tv_nsec += 1000000000; wait.tv_sec--; }
                if (wait.tv_sec < 0) return -110;
            }
            limit = &wait;
        }
        long r = sys6(454, (long)address, private_memory ? 15 : 11, (long)(uint32_t)value, limit ? (long)sizeof wait : 0, (long)limit, 0);
        return r < 0 ? -lx_errno((int)-r) : 0;
    }
    if (what == 1 || what == 10) { sys6(454, (long)address, private_memory ? 16 : 3, value > 0x7fffffff ? 0x7fffffff : (long)value, 0, 0, 0); return value ? 1 : 0; }
    if (what == 3 || what == 4 || what == 5) { /* requeue, wake-op: everybody on both is woken, which is allowed */
        if (what == 4 && *(volatile int *)address != (int)value3) return -11;
        sys6(454, (long)address, private_memory ? 16 : 3, 0x7fffffff, 0, 0, 0);
        if (what == 5) sys6(454, (long)address2, private_memory ? 16 : 3, 0x7fffffff, 0, 0, 0);
        return 1;
    }
    return -38;
}
/* A thread of the program ends (others go on): whoever waits for it is told, as Linux does. */
static void thread_end(void)
{
    struct thread *thread = me();
    if (thread->clear_tid) {
        *(volatile int *)thread->clear_tid = 0;
        sys6(454, (long)thread->clear_tid, 3, 0x7fffffff, 0, 0, 0);
        sys6(454, (long)thread->clear_tid, 16, 0x7fffffff, 0, 0, 0);
    }
    thread_note(thread->host_tid, 0);
    if (process) __sync_fetch_and_sub(&process->threads, 1);
    __sync_fetch_and_sub(&thread_count, 1);
    if (thread == &first_thread) for (;;) { struct timespec nap = {3600, 0}; nanosleep(&nap, NULL); } /* its stack is the process's: it just stops */
    pthread_exit(NULL);
}
static uint32_t ids[6], groups[32]; /* real, effective and saved user; the same for the group; other groups */
static int ngroups;
static long do_syscall(long n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    struct stat st;
    char host[PATHN];
    int use, dirfd = -100;
    const char *path = (const char *)a;
    switch (n) {
    case 0: return lx_read((int)a, (uint8_t *)b, c);
    case 1: if (fd_kind((int)a) == FD_EVENT) return lx_event_write((int)a, (const uint8_t *)b, c);
        if (fd_kind((int)a) >= FD_NULL) return (long)c;
        if (fd_kind((int)a) == FD_PTY) return pty_input((int)a, (const uint8_t *)b, c);
        if (fd_kind((int)a) == FD_NETLINK) return netlink_request((int)a, (const uint8_t *)b, c);
        if (fd_terminal((int)a)) return terminal_write((int)a, (const uint8_t *)b, c);
        return result(write((int)a, (void *)b, c));
    case 2: return lx_open(-100, (const char *)a, (int)b, (int)c);
    case 257: return lx_open((int)a, (const char *)b, (int)c, (int)d);
    case 85: return lx_open(-100, (const char *)a, 0x241, (int)b); /* creat */
    case 3: if ((int)a == terminal_fd || (int)a == dead_fd || (a < 8 && fd_gone[a])) return -9;
        peer_release((int)a); slave_gone((int)a);
        fd_mark((int)a, FD_PLAIN); folder_forget((int)a); fd_path_set((int)a, NULL);
        return lx_close((int)a);
    case 4: return lx_stat_at(-100, (const char *)a, (void *)b, 0);
    case 6: return lx_stat_at(-100, (const char *)a, (void *)b, 0x100);
    case 5: if (fd_kind((int)a) != FD_PLAIN) {
            if (fd_kind((int)a) == FD_TERMINAL && fd_term[a]) pts_stat((void *)b, fd_term[a]); else device_stat((void *)b, fd_kind((int)a));
            return 0; }
        if (fstat((int)a, &st)) return -lx_errno(errno); put_stat((void *)b, &st); return 0;
    case 262: return lx_stat_at((int)a, (const char *)b, (void *)c, (int)d);
    case 7: return lx_poll((struct pollfd *)a, b, (int)c);
    case 271: { const int64_t *t = (const int64_t *)c; return lx_poll((struct pollfd *)a, b, t ? wait_ms(t[0], t[1], 1000000) : -1); } /* ppoll */
    case 23: { const int64_t *t = (const int64_t *)e; return lx_select((int)a, (uint64_t *)b, (uint64_t *)c, (uint64_t *)d, t ? wait_ms(t[0], t[1], 1000) : -1); }
    case 270: { const int64_t *t = (const int64_t *)e; return lx_select((int)a, (uint64_t *)b, (uint64_t *)c, (uint64_t *)d, t ? wait_ms(t[0], t[1], 1000000) : -1); } /* pselect6 */
    case 8: folder_forget((int)a); return result(lseek((int)a, (off_t)b, (int)c));
    case 9: return lx_mmap(a, b, (int)c, (int)d, (int)e, (int64_t)f);
    case 10: return lx_mprotect(a, b, (int)c);
    case 11: return lx_munmap(a, b);
    case 12: { /* brk: a fixed reservation; never below its start */
        uint64_t start = (uint64_t)heap, top = start + heap_used;
        if (a >= start && a <= start + HEAP_SIZE) { heap_used = a - start; top = a; }
        return (long)top; }
    case 25: { /* mremap(old, old size, new size, flags): shrink in place; grow by moving, if allowed */
        uint64_t old_room = page_up(b), new_room = page_up(c);
        if ((a & 0xfff) || !c || pool_of(a)) return -22;
        if (new_room <= old_room) { if (new_room < old_room) lx_munmap(a + new_room, old_room - new_room); return (long)a; }
        if (!(d & 1)) return -12; /* not MREMAP_MAYMOVE */
        uint8_t *moved = mmap(NULL, new_room, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (moved == MAP_FAILED) return -12;
        memcpy(moved, (void *)a, b);
        span_add((uint64_t)moved, new_room);
        span_asked((uint64_t)moved, c);
        lx_munmap(a, old_room);
        return (long)moved; }
    case 28: case 26: return 0; /* madvise, msync */
    case 27: { /* mincore: which pages are in memory. Programs also use it to ask "is anything mapped here?" (-ENOMEM: no) */
        static uint8_t ours[4096];
        uint64_t first = page_down(a), last = page_up(a + b);
        if (a & 0xfff) return -22;
        for (uint64_t at = first; at < last;) {
            uint64_t part = last - at > sizeof ours * HOST_PAGE ? sizeof ours * HOST_PAGE : last - at;
            if (sys6(78, (long)at, (long)part, (long)ours, 0, 0, 0) < 0 || sys6(65, (long)at, (long)part, 1, 0, 0, 0) < 0) return -12; /* mincore, and msync to be told of holes */
            for (uint64_t page = at > a ? at : a; page < at + part && page < a + b; page += 4096) ((uint8_t *)c)[(page - a) >> 12] = ours[(page - at) / HOST_PAGE] & 1;
            at += part;
        }
        return 0; }
    case 13: return lx_sigaction((int)a, (void *)b, (void *)c);
    case 14: { uint64_t now = blocked; /* rt_sigprocmask */
        if (b) { uint64_t set = *(uint64_t *)b; now = a == 0 ? now | set : a == 1 ? now & ~set : set; }
        if (c) *(uint64_t *)c = blocked;
        if (b) set_blocked(now);
        return 0; }
    case 127: *(uint64_t *)a = waiting & blocked; return 0;
    case 131: { /* sigaltstack(new, old): {address, flags, size} */
        struct thread *thread = me();
        struct { uint64_t address; int32_t flags, pad; uint64_t size; } *want = (void *)a, *old = (void *)b;
        uint64_t rsp = thread->guest_rsp;
        int on_it = thread->alt_size && rsp - thread->alt_stack < thread->alt_size;
        if (old) { old->address = thread->alt_stack; old->size = thread->alt_size; old->flags = thread->alt_size ? on_it : 2; old->pad = 0; }
        if (want) {
            if (on_it) return -1; /* EPERM: not while a handler is running on it */
            if (want->flags & 2) thread->alt_stack = thread->alt_size = 0; /* SS_DISABLE */
            else { if (want->size < 2048) return -12; thread->alt_stack = want->address; thread->alt_size = want->size; }
        }
        return 0; }
    case 16: return lx_ioctl((int)a, b, c);
    case 17: if (fd_kind((int)a) != FD_PLAIN) return lx_read((int)a, (uint8_t *)b, c);
        return result(pread((int)a, (void *)b, c, (off_t)d));
    case 18: return result(pwrite((int)a, (const void *)b, c, (off_t)d));
    case 19: case 295: if (fd_kind((int)a) != FD_PLAIN) { long total = 0; /* the devices and the terminal: piece by piece */
            for (int i = 0; i < (int)c; i++) { const struct iovec *v = &((const struct iovec *)b)[i]; if (!v->iov_len) continue;
                long got = lx_read((int)a, v->iov_base, v->iov_len); if (got < 0) return total ? total : got; total += got; if ((size_t)got < v->iov_len) break; }
            return total; }
        if (n == 295) return result(preadv((int)a, (const struct iovec *)b, (int)c, (off_t)d));
        return result(readv((int)a, (const struct iovec *)b, (int)c));
    case 20: if (fd_kind((int)a) >= FD_NULL && fd_kind((int)a) != FD_EVENT) { long total = 0; for (int i = 0; i < (int)c; i++) total += (long)((const struct iovec *)b)[i].iov_len; return total; }
        if (fd_terminal((int)a) || fd_kind((int)a) == FD_PTY || fd_kind((int)a) == FD_NETLINK) { long total = 0;
            for (int i = 0; i < (int)c; i++) { const struct iovec *v = &((const struct iovec *)b)[i];
                long put = fd_kind((int)a) == FD_PTY ? pty_input((int)a, v->iov_base, v->iov_len) : fd_kind((int)a) == FD_NETLINK ? netlink_request((int)a, v->iov_base, v->iov_len) : terminal_write((int)a, v->iov_base, v->iov_len); if (put < 0) return total ? total : put; total += put; }
            return total; }
        return result(writev((int)a, (const struct iovec *)b, (int)c));
    case 296: return result(pwritev((int)a, (const struct iovec *)b, (int)c, (off_t)d));
    case 21: if (device_kind(path) != FD_PLAIN) return 0;
        ONE_PATH(1); return root_access(AT_FDCWD, host, (int)b);
    case 269: case 439: dirfd = (int)a; path = (const char *)b; if (device_kind(path) != FD_PLAIN) return 0;
        ONE_PATH(1);
        return root_access(use, host, (int)c); /* the PS5 has no faccessat */
    case 22: case 293: { int ends[2]; /* pipe, pipe2 */
        if (pipe(ends) != 0) return -lx_errno(errno);
        for (int i = 0; i < 2; i++) { fd_mark(ends[i], FD_PLAIN); fd_path_set(ends[i], NULL); ends[i] = settle(ends[i]); if (n == 293 && (b & 0x800)) fcntl(ends[i], F_SETFL, O_NONBLOCK); if (n == 293 && (b & 0x80000)) fcntl(ends[i], F_SETFD, FD_CLOEXEC); }
        memcpy((void *)a, ends, sizeof ends); return 0; }
    case 24: return 0; /* sched_yield */
    case 213: case 291: return lx_kqueue(n == 291 && (a & 0x80000), FD_PLAIN); /* epoll_create, epoll_create1 */
    case 233: return lx_epoll_ctl((int)a, (int)b, (int)c, (const void *)d);
    case 232: case 281: return lx_epoll_wait((int)a, (void *)b, (int)c, (long)(int)d); /* epoll_wait, epoll_pwait */
    case 441: { const int64_t *t = (const int64_t *)d; return lx_epoll_wait((int)a, (void *)b, (int)c, t ? t[0] * 1000 + (t[1] + 999999) / 1000000 : -1); } /* epoll_pwait2: a wait shorter than a millisecond is still a wait */
    case 283: { long made = lx_kqueue((int)b & 0x80000, FD_TIMER); /* timerfd_create(clock, flags) */
        if (made >= 0) { timers[made].every_ns = timers[made].next_ns = 0; timers[made].realtime = a == 0 || a == 8; timers[made].no_wait = (b & 0x800) != 0; }
        return made; }
    case 286: return lx_timer_set((int)a, (int)b, (const int64_t *)c, (int64_t *)d); /* timerfd_settime */
    case 287: return lx_timer_set((int)a, 0, NULL, (int64_t *)b);                    /* timerfd_gettime */
    case 282: return lx_signal_make((int)a, *(const uint64_t *)b, 0);            /* signalfd */
    case 289: return lx_signal_make((int)a, *(const uint64_t *)b, (int)d);       /* signalfd4 */
    case 284: return lx_event_make(0);       /* eventfd */
    case 290: return lx_event_make((int)b);  /* eventfd2 */
    case 32: { int made = dup((int)a);
        if (made >= 0) { fd_mark(made, fd_kind((int)a)); fd_path_set(made, a < 1024 ? fd_paths[a] : NULL); fd_copy(made, (int)a); made = settle(made); }
        return result(made); }
    case 33: case 292: { /* dup2, dup3 */
        if ((int)a == (int)b) return n == 33 ? (long)b : -22;
        if ((int)b == terminal_fd || (int)b == dead_fd || (a < 8 && fd_gone[a])) return -9;
        if (fcntl((int)a, F_GETFD) < 0) return -9;
        peer_release((int)b); slave_gone((int)b); /* what was at that number is closed by this */
        int made = dup2((int)a, (int)b);
        if (made >= 0 && b < 8) fd_gone[b] = 0;
        if (made >= 0) { fd_mark(made, fd_kind((int)a)); fd_copy(made, (int)a); folder_forget(made); fd_path_set(made, a < 1024 ? fd_paths[a] : NULL); if (n == 292 && (c & 0x80000)) fcntl(made, F_SETFD, FD_CLOEXEC); }
        return result(made); }
    case 35: case 230: { const int64_t *want = (const int64_t *)(n == 35 ? a : c); struct timespec ts = {want[0], want[1]};
        if (n == 230 && (b & 1)) { /* TIMER_ABSTIME: until that time on that clock, not for that long */
            struct timespec now;
            if (clock_gettime(a == 0 || a == 5 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &now)) return -lx_errno(errno);
            ts.tv_sec -= now.tv_sec; ts.tv_nsec -= now.tv_nsec;
            if (ts.tv_nsec < 0) { ts.tv_nsec += 1000000000; ts.tv_sec--; }
            if (ts.tv_sec < 0) return 0;
        }
        if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec > 999999999) return -22;
        uint64_t until = now_ns(0) + (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        while (signal_wake() >= 0) { /* a sleep that a signal can end; one the program does not handle, or a child's end, does not */
            struct kevent11 got[8];
            uint64_t now = now_ns(0);
            if (signal_ready()) {
                int64_t *left = (int64_t *)(n == 35 ? b : n == 230 && !(b & 1) ? d : 0);
                uint64_t rest = until > now ? until - now : 0;
                if (left) { left[0] = (int64_t)(rest / 1000000000); left[1] = (int64_t)(rest % 1000000000); }
                return -4;
            }
            if (now >= until) return 0;
            ts.tv_sec = (time_t)((until - now) / 1000000000); ts.tv_nsec = (long)((until - now) % 1000000000);
            sys6(363, signal_queue, 0, 0, (long)got, 8, (long)&ts);
        }
        return result(nanosleep(&ts, NULL)); }
    case 37: { struct itimerval timer = {{0, 0}, {(time_t)a, 0}}, before; setitimer(ITIMER_REAL, &timer, &before); return before.it_value.tv_sec; }
    case 38: return result(setitimer((int)a, (void *)b, (void *)c));
    case 36: return result(getitimer((int)a, (void *)b));
    case 39: return getpid();
    case 110: return getppid();
    case 40: return -22; /* sendfile: the caller then reads and writes */
    case 41: case 42: case 43: case 44: case 45: case 46: case 47: case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55: case 288: case 299: case 307:
        return lx_socketcall(n, a, b, c, d, e, f);
    case 60: if (thread_count > 1) thread_end(); /* one thread of several ends; the last one ends the process */
        lx_exit((int)a); return 0;
    case 231: lx_exit((int)a); return 0;
    case 61: { int status = 0; /* wait4 */
        int options = ((int)c & 3) | ((int)c & 8 ? WCONTINUED : 0);
        long pid = lx_wait((int)a, &status, options);
        if (pid < 0) return raw(pid);
        int as_linux = (pid >> 32) != 0;
        pid &= 0xffffffff;
        if (pid > 0 && b) *(int *)b = as_linux ? status : (int)wait_status(status);
        if (d) memset((void *)d, 0, 144);
        return pid; }
    case 62: { int sig = (int)b; if (sig < 0 || sig > 64) return -22; if (sig >= 32 || (sig && !to_bsd[sig])) return 0;
        return result(kill((pid_t)a, to_bsd[sig])); }
    case 63: { struct lx_utsname *u = (void *)a; memset(u, 0, sizeof *u);
        strcpy(u->f[0], "Linux"); strcpy(u->f[1], "ps5"); strcpy(u->f[2], "6.1.0-ps5term-native");
        strcpy(u->f[3], "#1"); strcpy(u->f[4], "x86_64"); return 0; }
    case 72: return lx_fcntl((int)a, (int)b, c);
    case 73: return 0; /* flock: granted (one user) */
    case 74: case 75: return result(fsync((int)a));
    case 76: ONE_PATH(1); return result(truncate(host, (off_t)b));
    case 77: return result(ftruncate((int)a, (off_t)b));
    case 285: if (b == 0 && fstat((int)a, &st) == 0 && (uint64_t)st.st_size < c + d) return result(ftruncate((int)a, (off_t)(c + d))); /* fallocate: at least that long */
        return b == 0 ? 0 : -95;
    case 200: case 234: { uint64_t tid = n == 200 ? a : b; int sig = (int)(n == 200 ? b : c); /* tkill, tgkill */
        if (!threads_started || (int)tid == my_pid) return do_syscall(62, (uint64_t)getpid(), (uint64_t)sig, 0, 0, 0, 0);
        if (sig < 0 || sig > 64) return -22;
        if (sig >= 32 || (sig && !to_bsd[sig])) return 0;
        return raw(sys3(433, tid, to_bsd[sig], 0)); } /* thr_kill */
    case 79: { /* getcwd */
        if (!root_len) return getcwd((char *)a, b) ? (long)strlen((char *)a) + 1 : -lx_errno(errno);
        if (strlen(gcwd) + 1 > b) return -34;
        strcpy((char *)a, gcwd); return (long)strlen(gcwd) + 1; }
    case 80: { char seen[PATHN];
        long r = resolve(path, host, 1, seen);
        if (r) return r;
        if (chdir(host) != 0) return -lx_errno(errno);
        if (root_len) strcpy(gcwd, seen);
        return 0; }
    case 81: if (fchdir((int)a) != 0) return -lx_errno(errno);
        if (root_len && a < 1024 && fd_paths[a]) strcpy(gcwd, fd_paths[a]);
        else if (root_len && getcwd(host, sizeof host)) to_guest(host, gcwd);
        return 0;
    case 82: return two_paths(501, -100, (const char *)a, -100, (const char *)b, 0);
    case 264: case 316: return two_paths(501, (int)a, (const char *)b, (int)c, (const char *)d, 0);
    case 86: case 265: { char host2[PATHN]; int use2; /* link: a copy */
        if (n == 86) { c = (uint64_t)-100; d = b; b = a; a = (uint64_t)-100; }
        long r = at_path((int)a, (const char *)b, host, 0, &use);
        if (!r) r = at_path((int)c, (const char *)d, host2, 0, &use2);
        if (r) return r;
        if (!root_len || use != AT_FDCWD || use2 != AT_FDCWD) return -1;
        return copy_file(host, host2); }
    case 83: ONE_PATH(0); return result(mkdir(host, (mode_t)b | 0700));
    case 258: dirfd = (int)a; path = (const char *)b; ONE_PATH(0);
        if (use == AT_FDCWD) return result(mkdir(host, (mode_t)c | 0700));
        return raw(sys6(496, use, (long)host, (long)c | 0700, 0, 0, 0));
    case 84: ONE_PATH(0); return result(rmdir(host));
    case 87: ONE_PATH(0); if (lstat(host, &st) == 0 && socket_shaped(&st)) socket_unlinked(host);
        return result(unlink(host));
    case 263: dirfd = (int)a; path = (const char *)b; ONE_PATH(0);
        if (use == AT_FDCWD && !(c & 0x200) && lstat(host, &st) == 0 && socket_shaped(&st)) socket_unlinked(host);
        if (use == AT_FDCWD) return result(c & 0x200 ? rmdir(host) : unlink(host));
        return raw(sys6(503, use, (long)host, c & 0x200 ? 0x800 : 0, 0, 0, 0));
    case 88: case 266: if (n == 266) dirfd = (int)b;
        path = (const char *)(n == 88 ? b : c); ONE_PATH(0);
        if (!root_len || use != AT_FDCWD) return -1; /* no links on the PS5's own folders */
        return link_make((const char *)a, host);
    case 89: ONE_PATH(0);
        { const char *known = proc_link(path); if (known) { size_t size = strlen(known); if (size > c) size = c; memcpy((void *)b, known, size); return (long)size; } }
        { char target[PATHN]; ssize_t got = root_len ? link_read(host, target, sizeof target) : readlink(host, target, sizeof target - 1);
          if (got < 0) { struct stat there; return !root_len ? -lx_errno(errno) : lstat(host, &there) != 0 ? -lx_errno(errno) : -22; }
          if ((uint64_t)got > c) got = (ssize_t)c;
          memcpy((void *)b, target, (size_t)got); return got; }
    case 267: dirfd = (int)a; path = (const char *)b; ONE_PATH(0);
        { const char *known = proc_link(path); if (known) { size_t size = strlen(known); if (size > d) size = d; memcpy((void *)c, known, size); return (long)size; } }
        if (use != AT_FDCWD) return raw(sys6(500, use, (long)host, (long)c, (long)d, 0, 0));
        { char target[PATHN]; ssize_t got = root_len ? link_read(host, target, sizeof target) : readlink(host, target, sizeof target - 1);
          if (got < 0) { struct stat there; return !root_len ? -lx_errno(errno) : lstat(host, &there) != 0 ? -lx_errno(errno) : -22; }
          if ((uint64_t)got > d) got = (ssize_t)d;
          memcpy((void *)c, target, (size_t)got); return got; }
    /* modes keep the owner's read and write: the program believes it is root, who needs neither */
    case 90: ONE_PATH(1); if (stat(host, &st) != 0) return -lx_errno(errno);
        if (socket_shaped(&st)) return 0; /* the stand-in for a socket keeps its mode: that is what marks it */
        return result(chmod(host, ((mode_t)b & 0777) | (S_ISDIR(st.st_mode) ? 0700 : 0600)));
    case 268: case 452: dirfd = (int)a; path = (const char *)b; ONE_PATH(1); /* fchmodat, fchmodat2 (the same with flags) */
        if (sys6(493, use, (long)host, (long)&st, 0, 0, 0) < 0) return -2;
        if (socket_shaped(&st)) return 0;
        if (use == AT_FDCWD) return result(chmod(host, ((mode_t)c & 0777) | (S_ISDIR(st.st_mode) ? 0700 : 0600)));
        return raw(sys6(490, use, (long)host, ((long)c & 0777) | (S_ISDIR(st.st_mode) ? 0700 : 0600), 0, 0, 0));
    case 91: if (fstat((int)a, &st) != 0) return -lx_errno(errno);
        return result(fchmod((int)a, ((mode_t)b & 0777) | (S_ISDIR(st.st_mode) ? 0700 : 0600)));
    case 92: case 93: case 94: case 260: return 0; /* chown family: the program believes it is root; owners are not kept */
    case 95: return umask((mode_t)a);
    case 96: { struct timeval tv; gettimeofday(&tv, NULL); if (a) { ((int64_t *)a)[0] = tv.tv_sec; ((int64_t *)a)[1] = tv.tv_usec; } return 0; }
    case 97: case 302: { uint64_t *limit = (uint64_t *)(n == 97 ? b : d); int what = (int)(n == 97 ? a : b);
        if (limit) { limit[0] = limit[1] = ~0ull; if (what == 7) limit[0] = limit[1] = 1024; if (what == 3) limit[0] = STACK_SIZE; }
        return 0; }
    case 160: return 0;
    case 98: memset((void *)b, 0, 144); return 0; /* getrusage */
    case 99: { uint64_t *info = (uint64_t *)a; memset(info, 0, 112); struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        info[0] = (uint64_t)ts.tv_sec; info[4] = 8ull << 30; info[5] = 4ull << 30; ((uint16_t *)info)[40] = 1; ((uint32_t *)info)[26] = 1; return 0; }
    case 100: { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); if (a) memset((void *)a, 0, 32); return ts.tv_sec * 100 + ts.tv_nsec / 10000000; }
    /* Who the program is: root at first, then whoever it makes itself (a package manager's
     * download helper drops to its own user and checks that it did). Kept here only: on the
     * PS5 every process stays the one user it was started as. */
    case 102: return ids[0]; case 107: return ids[1]; case 104: return ids[3]; case 108: return ids[4];
    case 105: ids[0] = ids[1] = ids[2] = (uint32_t)a; return 0;
    case 106: ids[3] = ids[4] = ids[5] = (uint32_t)a; return 0;
    case 113: case 114: { uint32_t *who = ids + (n == 113 ? 0 : 3);
        if ((int)a != -1) who[0] = (uint32_t)a; if ((int)b != -1) who[1] = who[2] = (uint32_t)b; return 0; }
    case 117: case 119: { uint32_t *who = ids + (n == 117 ? 0 : 3);
        if ((int)a != -1) who[0] = (uint32_t)a; if ((int)b != -1) who[1] = (uint32_t)b; if ((int)c != -1) who[2] = (uint32_t)c; return 0; }
    case 118: case 120: { uint32_t *who = ids + (n == 118 ? 0 : 3);
        *(uint32_t *)a = who[0]; *(uint32_t *)b = who[1]; *(uint32_t *)c = who[2]; return 0; }
    case 122: case 123: { uint32_t *who = ids + (n == 122 ? 1 : 4), before = *who; (void)who; return before; } /* setfsuid, setfsgid */
    case 115: if (a && a < (uint64_t)ngroups) return -22;
        if (a) memcpy((void *)b, groups, sizeof *groups * (size_t)ngroups);
        return ngroups;
    case 116: if (a > 32) return -22;
        ngroups = (int)a; memcpy(groups, (void *)b, sizeof *groups * a); return 0;
    case 109: return result(setpgid((pid_t)a, (pid_t)b));
    case 111: return getpgrp();
    case 112: { long made = result(setsid()); if (made >= 0) { my_terminal = -1; if (process) process->terminal = -1; } return made; } /* a new session has no terminal yet */
    case 121: return result(getpgid((pid_t)a));
    case 124: return result(getsid((pid_t)a));
    case 132: case 235: case 280: case 261: return 0; /* utime, utimes, utimensat, futimesat: accepted, times unchanged */
    case 133: case 259: return -1; /* mknod: not permitted */
    case 137: case 138: { uint64_t *out = (uint64_t *)b; struct statfs fs; /* statfs, fstatfs */
        if (n == 137) { ONE_PATH(1); if (statfs(host, &fs) != 0) return -lx_errno(errno); }
        else if (fstatfs((int)a, &fs) != 0) return -lx_errno(errno);
        memset(out, 0, 120);
        out[0] = 0xef53; out[1] = fs.f_bsize; out[2] = fs.f_blocks; out[3] = fs.f_bfree; out[4] = (uint64_t)fs.f_bavail;
        out[5] = fs.f_files; out[6] = (uint64_t)fs.f_ffree; out[8] = 255; out[9] = fs.f_bsize; return 0; }
    case 157: return 0; /* prctl */
    case 158: if (a == 0x1002) { guest_fs = b; return 0; } if (a == 0x1003) { *(uint64_t *)b = guest_fs; return 0; } return -22;
    case 161: return -1; /* chroot */
    case 162: sync(); return 0;
    case 186: return me()->tid;
    case 218: me()->clear_tid = a; return me()->tid; /* set_tid_address */
    case 201: { time_t now = time(NULL); if (a) *(int64_t *)a = now; return now; }
    case 202: return lx_futex(a, (int)b, c, d, e, f);
    case 203: return 0;
    case 204: if (b >= 8) { memset((void *)c, 0, b); *(uint64_t *)c = 1; return 8; } return -22; /* sched_getaffinity: one CPU */
    case 217: return lx_getdents64((int)a, (uint8_t *)b, c);
    case 228: { struct timespec ts; if (clock_gettime(a == 0 || a == 5 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts)) return -lx_errno(errno);
        ((int64_t *)b)[0] = ts.tv_sec; ((int64_t *)b)[1] = ts.tv_nsec; return 0; }
    case 229: if (b) { ((int64_t *)b)[0] = 0; ((int64_t *)b)[1] = 1; } return 0;
    case 273: return 0; /* set_robust_list */
    case 318: { uint8_t *out = (void *)a; for (uint64_t i = 0; i < b; i++) out[i] = (uint8_t)arc4random(); return (long)b; }
    default:
        if (trace) say("[lxrun: system call %ld not provided]\n", n);
        return -38;
    }
}

/* A new thread of the program: a thread of the PS5's with its own block of runner state and
 * its own stack for the runner, which starts by loading the registers its maker had after
 * the call (with 0 as the call's answer, on the stack it was given). */
#define THREAD_ROOM 0x48000ul /* the block (16 KiB) and the runner's stack (272 KiB) */
static void *thread_begin(void *argument)
{
    struct thread *thread = argument;
    long tid = 0;
    set_gs(thread);
    thread->host = get_fs();
    sys3(432, &tid, 0, 0); /* thr_self */
    thread->tid = thread->host_tid = (int)tid;
    thread_note(thread->host_tid, 1);
    if (process) __sync_fetch_and_add(&process->threads, 1);
    if (thread->set_parent) *(int *)thread->set_parent = thread->tid;
    if (thread->set_child) *(int *)thread->set_child = thread->tid;
    set_blocked(thread->mask);
    thread->started = 1;
    set_fs(thread->guest);
    __asm__ volatile("jmp thread_resume");
    __builtin_unreachable();
}
static long lx_thread(uint64_t flags, uint64_t stack, int *parent_tid, int *child_tid, uint64_t tls, uint64_t *context)
{
    pthread_attr_t attributes;
    pthread_t made;
    struct thread *thread = mmap(NULL, THREAD_ROOM, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (thread == MAP_FAILED) return -12;
    memcpy(thread->context, context, sizeof thread->context);
    thread->context[R_RAX] = 0; thread->context[R_RSP] = stack;
    memcpy(thread->vectors, fpu_state, 512);
    thread->guest = flags & 0x80000 ? tls : guest_fs;
    thread->mask = blocked;
    thread->set_parent = flags & 0x00100000 ? (uint64_t)parent_tid : 0;
    thread->set_child = flags & 0x01000000 ? (uint64_t)child_tid : 0;
    thread->clear_tid = flags & 0x00200000 ? (uint64_t)child_tid : 0;
    thread->stack_top = (uint8_t *)thread + THREAD_ROOM - 64;
    if (!me()->host_tid) { long own = 0; sys3(432, &own, 0, 0); me()->host_tid = (int)own; thread_note((int)own, 1); }
    threads_started = 1;
    __sync_fetch_and_add(&thread_count, 1);
    if (pthread_attr_init(&attributes) != 0 || pthread_attr_setstack(&attributes, (uint8_t *)thread + 0x4000, THREAD_ROOM - 0x4000) != 0 ||
        pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED) != 0 || pthread_create(&made, &attributes, thread_begin, thread) != 0) {
        __sync_fetch_and_sub(&thread_count, 1);
        munmap(thread, THREAD_ROOM);
        return -11;
    }
    while (!thread->started) sys3(331, 0, 0, 0);
    return thread->tid;
}

/* fork, and the forms of clone that mean "another process". The child continues after the
 * system call with 0, on the stack it was given if it was given one. */
static long lx_fork(uint64_t flags, uint64_t stack, int *parent_tid, int *child_tid, uint64_t tls, uint64_t *context)
{
    if (flags & 0x10000) return lx_thread(flags, stack, parent_tid, child_tid, tls, context);
    fflush(NULL);
    lock_tables(); /* no other thread is half-way through a table when the copy is made */
    struct thread *thread = me();
    pid_t before = getpid(), pid = fork();
    if (pid == 0 && getpid() == before) { /* diagnosis: the call said "you are the child" to the parent */
        if (trace) say("[lxrun: fork answered 0 in the parent %d, error %d]\n", before, errno);
        pid = -1; errno = EAGAIN;
    }
    if (pid < 0) {
        int why = errno;
        unlock_tables();
        if (trace) say("[lxrun: the PS5 would not start another process: error %d]\n", why);
        return why ? -lx_errno(why) : -11;
    }
    if (pid == 0) {
        set_gs(thread); /* the child is this thread alone */
        tables_busy = 0; thread_count = 1; thread->tid = getpid(); thread->host_tid = 0; memset(thread_ids, 0, sizeof thread_ids);
        process_forked(before);
        slaves_forked(getpid());
        for (int fd = 0; fd <= fd_high && fd < 1024; fd++) if (fd_kinds[fd] == FD_TIMER || fd_kinds[fd] == FD_SIGNAL) fd_kinds[fd] = FD_PLAIN; /* a kqueue is not handed down: those numbers are free here */
        is_top = 0; group_leader = 0; my_pid = getpid(); waiting = 0;
        /* from here on this process collects its signals itself (see collect) */
        collected_signals = 1; caught_bsd = 0;
        if (threads_suspended) { threads_suspended = 0; for (int n = 1; n < 32; n++) sync_action(n); } /* those threads are not in this process */
        for (int n = 1; n < 32; n++) if (to_bsd[n] && (actions[n].handler > 1 || forwarded(to_bsd[n]))) sync_action(n);
        set_blocked(blocked);
        if (stack) context[R_RSP] = stack;
        if (flags & 0x80000) guest_fs = tls;
        if ((flags & 0x01000000) && child_tid) *child_tid = my_pid;
        return 0;
    }
    slaves_forked(pid);
    unlock_tables();
    if ((flags & 0x00100000) && parent_tid) *parent_tid = pid;
    return pid;
}

/* One system call of the program's. `context` holds its registers, the instruction pointer
 * already past the call; `again` is where to send it to make the call once more. On return
 * the context is what the program is to continue with. */
static void step(uint64_t *context, uint64_t again)
{
    me()->guest_rsp = context[R_RSP];
    int lx = next_waiting(0);
    if (lx) { /* a signal first; the system call is made again when its handler is done */
        context[R_RIP] = again;
        deliver(lx, context, fpu_state, blocked);
        return;
    }
    long number = (long)context[R_RAX];
    uint64_t a = context[R_RDI], b = context[R_RSI], c = context[R_RDX], d = context[R_R10], e = context[R_R8], f = context[R_R9];
    if (trace > 1) say("[%d: %ld(%llx, %llx, %llx, %llx)", my_pid, number, (unsigned long long)a, (unsigned long long)b, (unsigned long long)c, (unsigned long long)d);
    long answer;
    switch (number) {
    case 15: undo_deliver(context); if (trace > 1) say(" back from a handler]\n"); return;
    case 34: lx_sigsuspend(blocked, context); return;
    case 130: lx_sigsuspend(*(uint64_t *)a, context); return;
    case 57: case 58: answer = lx_fork(0, 0, NULL, NULL, 0, context); break;
    case 56: answer = lx_fork(a, b, (int *)c, (int *)d, e, context); break;
    case 435: answer = -38; break; /* clone3: the C library then uses clone */
    case 59: lock_tables(); answer = lx_exec((const char *)a, (char *const *)b, (char *const *)c); unlock_tables(); break;
    default: {
        static const uint8_t may_wait[] = {0, 1, 7, 17, 18, 19, 20, 23, 35, 42, 43, 44, 45, 46, 47, 61, 62, 200, 202, 230, 232, 234};
        int waits = number == 281 || number == 441 || number == 270 || number == 271 || number == 288 || number == 295 || number == 296 || number == 299 || number == 307 || number == 60 || number == 231;
        for (unsigned i = 0; i < sizeof may_wait && !waits; i++) waits = number == may_wait[i];
        /* pselect6, ppoll, epoll_pwait(2): a signal mask for the length of the wait */
        const uint64_t *mask = number == 270 ? (f ? *(const uint64_t *const *)f : NULL) : number == 271 ? (const uint64_t *)d : number == 281 || number == 441 ? (const uint64_t *)e : NULL;
        if (mask) {
            uint64_t before = blocked;
            set_blocked(*mask);
            signal_wake(); /* watching before looking, so that none falls between */
            lx = next_waiting(1);
            answer = lx ? -4 : do_syscall(number, a, b, c, d, e, f);
            if (!lx) lx = next_waiting(1);
            if (trace > 1) say(" = %ld]\n", answer);
            context[R_RAX] = (uint64_t)answer;
            if (lx) deliver(lx, context, fpu_state, before); else set_blocked(before);
            return;
        }
        if (!waits) lock_tables();
        answer = do_syscall(number, a, b, c, d, e, f);
        if (!waits) unlock_tables();
    }
    }
    if (trace > 1) say(" = %ld]\n", answer);
    if (exit_log >= 0) { recent[recent_at % 12].number = (int)number; recent[recent_at++ % 12].answer = answer; }
    context[R_RAX] = (uint64_t)answer;
    if ((lx = next_waiting(number == 232 || number == 281 || number == 441 || number == 270 || number == 271 || number == 61 || number == 7 || number == 23 || number == 35 || number == 230 || number == 62 || number == 200 || number == 234)) != 0) { /* at once after a wait, and after sending a signal (it may be to itself) */
        if (answer == -4 && (actions[lx].flags & 0x10000000)) { context[R_RAX] = (uint64_t)number; context[R_RIP] = again; } /* SA_RESTART */
        deliver(lx, context, fpu_state, blocked);
    }
}

/* By trap: entered straight from the kernel (installed with a raw sigaction, so no library
 * wrapper runs first). The program's thread pointer is live here: switch to ours before
 * anything that uses thread-local data. */
static void on_trap(int sig, void *info, uint64_t *context)
{
    (void)sig; (void)info;
    __asm__ volatile("fxsave64 %gs:0x200");
    uint64_t live = get_fs();
    set_fs(host_fs);
    uint8_t *at = (uint8_t *)context[R_RIP];
    if (!was_syscall(at)) {
        say("[lxrun: %s: illegal instruction at %p: %02x %02x %02x %02x %02x %02x]\n", exe_path, (void *)at, at[0], at[1], at[2], at[3], at[4], at[5]);
        terminal_end(); fflush(NULL); leave_process(132);
    }
    guest_fs = live;
    if (fp_offset >= 0) memcpy(fpu_state, (uint8_t *)context + fp_offset, 512);
    context[R_RIP] += 2;
    step(context, (uint64_t)at);
    leave(context);
}

/* By jump: a stub (see make_stub) arrives here with the program's registers untouched but
 * rax, which it has put away, and the call's place in the table in rax. The registers
 * go into the same layout a trap gives, the runner continues on a stack of its own, and
 * afterwards the program is resumed from that layout: at the stub's second half, or
 * wherever a signal handler or its return says. Nothing here needs the kernel. */
uint8_t thunk_stack[256 * 1024] __attribute__((aligned(64), used)); /* the first thread's; others get their own */
__attribute__((used)) void thunk_c(void)
{
    struct thread *thread = me();
    uint64_t *context = thread->context;
    /* The commonest calls on plain descriptors, answered without leaving the program's thread
     * pointer (nothing here may touch the C library): two kernel entries fewer each. */
    if (!trace && !(waiting & ~thread->mask) && !collect_due()) {
        uint64_t a = context[R_RDI], b = context[R_RSI], c = context[R_RDX], d = context[R_R10];
        long r = 0;
        int fast = 1;
        switch ((long)context[R_RAX]) {
        case 0: if (a < 1024 && fd_kinds[a] == FD_PLAIN) r = sys6(3, (long)a, (long)b, (long)c, 0, 0, 0);
            else if (a < 1024 && fd_kinds[a] == FD_NULL) r = 0;
            else if (a < 1024 && fd_kinds[a] == FD_ZERO) { memset((void *)b, 0, c); r = (long)c; }
            else fast = 0;
            break;
        case 1: if (a < 1024 && fd_kinds[a] == FD_PLAIN) r = sys6(4, (long)a, (long)b, (long)c, 0, 0, 0);
            else if (a < 1024 && fd_kinds[a] >= FD_NULL && fd_kinds[a] <= FD_RANDOM) r = (long)c;
            else fast = 0;
            break;
        case 17: if (a < 1024 && fd_kinds[a] == FD_PLAIN) r = sys6(475, (long)a, (long)b, (long)c, (long)d, 0, 0); else fast = 0; break;
        case 18: if (a < 1024 && fd_kinds[a] == FD_PLAIN) r = sys6(476, (long)a, (long)b, (long)c, (long)d, 0, 0); else fast = 0; break;
        case 39: r = my_pid; break;
        case 228: r = sys6(232, a == 0 || a == 5 ? 0 : 4, (long)b, 0, 0, 0, 0); break; /* clock_gettime: real time, or time since start */
        default: fast = 0;
        }
        if (fast && r != -EINTR) { /* an interrupted one is made again the full way, where the signal is seen to */
            context[R_RAX] = (uint64_t)(r < 0 ? -lx_errno((int)-r) : r);
            context[R_RIP] = site_tail[thread->site];
            return;
        }
    }
    set_fs(thread->host);
    thread->own_stack = 1;
    context[R_RIP] = site_tail[thread->site];
    step(context, site_again[thread->site]);
    thread->own_stack = 0;
    set_fs(thread->guest);
}
/* Load the registers kept for this thread and continue the program there. */
__attribute__((naked)) void thunk_entry(void)
{
    __asm__("mov %rax, %gs:0x140\n" /* the stub left the call's place in the table here, and the program's rax at 0x78 */
            "mov %rsp, %gs:0xf8\n"
            "mov %rdi, %gs:0x48\n mov %rsi, %gs:0x50\n mov %rdx, %gs:0x58\n"
            "mov %rcx, %gs:0x60\n mov %r8, %gs:0x68\n mov %r9, %gs:0x70\n"
            "mov %rbx, %gs:0x80\n mov %rbp, %gs:0x88\n mov %r10, %gs:0x90\n"
            "mov %r11, %gs:0x98\n mov %r12, %gs:0xa0\n mov %r13, %gs:0xa8\n"
            "mov %r14, %gs:0xb0\n mov %r15, %gs:0xb8\n"
            "mov %gs:0x148, %rsp\n" /* the runner's own stack from here on */
            "pushfq\n pop %rax\n mov %rax, %gs:0xf0\n"
            "fxsave64 %gs:0x200\n"
            "cld\n"
            "call thunk_c\n"
            ".globl thread_resume\n thread_resume:\n"
            "fxrstor64 %gs:0x200\n"
            "mov %gs:0x148, %rsp\n"
            "pushq %gs:0xf0\n popfq\n"
            "mov %gs:0x78, %rax\n mov %gs:0x80, %rbx\n mov %gs:0x60, %rcx\n"
            "mov %gs:0x58, %rdx\n mov %gs:0x50, %rsi\n mov %gs:0x48, %rdi\n"
            "mov %gs:0x88, %rbp\n mov %gs:0x68, %r8\n mov %gs:0x70, %r9\n"
            "mov %gs:0x90, %r10\n mov %gs:0x98, %r11\n mov %gs:0xa0, %r12\n"
            "mov %gs:0xa8, %r13\n mov %gs:0xb0, %r14\n mov %gs:0xb8, %r15\n"
            "mov %gs:0xf8, %rsp\n"
            "jmp *%gs:0xe0\n");
}

/* Once, before any program runs: find where the kernel keeps the interrupted code's vector
 * registers in a signal context, by trapping with a known value in one of them. (The kernel
 * may hand a handler fresh vector registers; then the saved ones are the only copy.) */
static const uint8_t probe_value[16] = {0x5a, 0xc3, 0x11, 0x7e, 0x9d, 0x02, 0xf4, 0x68, 0x3b, 0xe7, 0x90, 0x1c, 0xa5, 0x4d, 0x76, 0x2f};
static int probe_live, probe_gs;
static void on_probe(int sig, void *info, uint64_t *context)
{
    (void)sig; (void)info;
    uint8_t now[16];
    __asm__ volatile("movdqu %%xmm7, %0" : "=m"(now));
    probe_live = memcmp(now, probe_value, 16) == 0;
    probe_gs = me() == &first_thread;
    const uint8_t *bytes = (const uint8_t *)context;
    for (int offset = 0x100; offset + 512 <= 0x700; offset += 8)
        if (memcmp(bytes + offset + 160 + 7 * 16, probe_value, 16) == 0) { fp_offset = offset; break; }
    context[R_RIP] += 2;
}
/* Second and third: where the context keeps the thread pointer and the signal mask, and
 * whether a handler's ordinary return puts back what the handler wrote there. */
static uint64_t probe_tls[16];
static const uint32_t probe_mask = 1u << (SIGUSR1 - 1) | 1u << (SIGUSR2 - 1) | 1u << (SIGWINCH - 1) | 1u << (SIGURG - 1);
static void on_probe_where(int sig, void *info, uint64_t *context)
{
    (void)sig; (void)info;
    for (int word = 0x100 / 8; word < 0x700 / 8 && fs_count < 4; word++) if (context[word] == host_fs) fs_slots[fs_count++] = word;
    const uint8_t *bytes = (const uint8_t *)context;
    for (int offset = 0; offset < 0x48; offset += 4) { uint32_t value; memcpy(&value, bytes + offset, 4); if (value == probe_mask) { mask_offset = offset; break; } }
    context[R_RIP] += 2;
}
static void on_probe_write(int sig, void *info, uint64_t *context)
{
    (void)sig; (void)info;
    for (int i = 0; i < fs_count; i++) context[fs_slots[i]] = (uint64_t)probe_tls;
    uint32_t mask[4] = {1u << (SIGUSR2 - 1), 0, 0, 0};
    memcpy((uint8_t *)context + mask_offset, mask, sizeof mask);
    context[R_RIP] += 2;
}
static void probe_context(void)
{
    host_action(SIGILL, (void *)on_probe);
    __asm__ volatile("movdqu %0, %%xmm7\n ud2" : : "m"(probe_value) : "xmm7");
    uint32_t mask[4] = {probe_mask, 0, 0, 0}, none[4] = {0, 0, 0, 0}, now[4] = {0, 0, 0, 0};
    sys3(340, 3, mask, 0);
    host_action(SIGILL, (void *)on_probe_where);
    __asm__ volatile("ud2");
    uint64_t fs_after = 0;
    if (fs_count && mask_offset >= 0 && fp_offset >= 0) {
        host_action(SIGILL, (void *)on_probe_write);
        __asm__ volatile("ud2");
        fs_after = get_fs(); /* no library call until the thread pointer is ours again */
        set_fs(host_fs);
        sys3(340, 3, 0, now);
        by_kernel = fs_after == (uint64_t)probe_tls && now[0] == 1u << (SIGUSR2 - 1);
    }
    sys3(340, 3, none, 0);
    if (getenv("LXRUN_JUMP")) by_kernel = 0;
    if (!probe_gs) { say("lxrun: this console does not keep the GS base for a signal handler; the runner depends on it\n"); _exit(125); }
    if (trace) say("[lxrun: context: vector registers +0x%x (a handler %s them live), thread pointer at %d place(s) from +0x%x, mask +0x%x; return through the kernel: %s]\n",
                   (unsigned)fp_offset, probe_live ? "also has" : "does not have", fs_count, fs_count ? (unsigned)fs_slots[0] * 8 : 0u, (unsigned)mask_offset, by_kernel ? "yes" : "no");
}

/* ---- installing a root folder ------------------------------------------------------------- */

/* The root folders lxrun can fetch itself: over plain HTTP, checked against a SHA-256 kept
 * here, so what is unpacked is exactly the published file. */
static const struct { const char *name, *host, *path, *sha256, *label; } known_roots[] = {
    {"alpine", "dl-cdn.alpinelinux.org", "/alpine/v3.25/releases/x86_64/alpine-minirootfs-3.25.1-x86_64.tar.gz",
     "b1382140c8e6c1b83d2aa7a1e2f1ea96d049110e9e75f79ea64af63ec0fa5a53", "Alpine Linux 3.25.1 (x86-64)"},
    {"ubuntu", "cdimage.ubuntu.com", "/ubuntu-base/releases/24.04/release/ubuntu-base-24.04.5-base-amd64.tar.gz",
     "e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86", "Ubuntu Base 24.04.5 LTS (x86-64)"},
};
/* The address of a host name: one question to a public resolver (the PS5's own resolver is
 * not reachable by number), the first address in the answer. */
static int lookup(const char *name, uint8_t address[4])
{
    static const uint8_t resolvers[2][4] = {{1, 1, 1, 1}, {8, 8, 8, 8}};
    for (int which = 0; which < 2; which++) {
        uint8_t query[300], answer[600], to[16] = {16, AF_INET, 0, 53};
        size_t at = 12;
        memset(query, 0, 12);
        query[0] = 0x4c; query[1] = (uint8_t)(0x58 + which); query[2] = 1; query[5] = 1; /* an id, recursion wanted, one question */
        for (const char *label = name; *label;) {
            size_t length = strcspn(label, ".");
            if (!length || length > 63 || at + length + 6 > sizeof query) return -1;
            query[at++] = (uint8_t)length; memcpy(query + at, label, length); at += length;
            label += length; if (*label == '.') label++;
        }
        query[at++] = 0; query[at++] = 0; query[at++] = 1; query[at++] = 0; query[at++] = 1; /* type A, class IN */
        memcpy(to + 4, resolvers[which], 4);
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return -1;
        struct timeval patience = {3, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
        long got = sendto(fd, query, at, 0, to, 16) == (long)at ? recvfrom(fd, answer, sizeof answer, 0, 0, 0) : -1;
        close(fd);
        if (got < 12 || answer[0] != query[0] || answer[1] != query[1] || (answer[3] & 15) != 0) continue;
        size_t p = 12;
        for (int questions = answer[4] << 8 | answer[5]; questions > 0 && p < (size_t)got; questions--) { /* skip the question */
            while (p < (size_t)got && answer[p] && (answer[p] & 0xc0) != 0xc0) p += 1u + answer[p];
            p += (p < (size_t)got && (answer[p] & 0xc0) == 0xc0 ? 2 : 1) + 4;
        }
        for (int answers = answer[6] << 8 | answer[7]; answers > 0 && p + 12 <= (size_t)got; answers--) {
            while (p < (size_t)got && answer[p] && (answer[p] & 0xc0) != 0xc0) p += 1u + answer[p];
            p += p < (size_t)got && (answer[p] & 0xc0) == 0xc0 ? 2 : 1;
            if (p + 10 > (size_t)got) break;
            unsigned type = (unsigned)answer[p] << 8 | answer[p + 1], length = (unsigned)answer[p + 8] << 8 | answer[p + 9];
            p += 10;
            if (type == 1 && length == 4 && p + 4 <= (size_t)got) { memcpy(address, answer + p, 4); return 0; }
            p += length;
        }
    }
    return -1;
}
/* GET http://host/path into memory. Returns the body (to be given back with munmap of
 * *room bytes) and its size, or NULL. */
static uint8_t *fetch(const char *host, const char *path, size_t *size, size_t *room)
{
    uint8_t address[4], to[16] = {16, AF_INET, 0, 80};
    char request[700], head[4096];
    if (lookup(host, address) != 0) { printf("cannot find the address of %s (is the PS5 online?)\n", host); return NULL; }
    memcpy(to + 4, address, 4);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, to, 16) != 0) { printf("cannot connect to %s\n", host); if (fd >= 0) close(fd); return NULL; }
    int length = snprintf(request, sizeof request, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: lxrun\r\nConnection: close\r\n\r\n", path, host);
    if (write(fd, request, (size_t)length) != length) { close(fd); return NULL; }
    size_t have = 0, body_at = 0;
    while (have < sizeof head - 1 && !body_at) {
        ssize_t got = read(fd, head + have, sizeof head - 1 - have);
        if (got <= 0) break;
        have += (size_t)got; head[have] = 0;
        char *end = strstr(head, "\r\n\r\n");
        if (end) body_at = (size_t)(end - head) + 4;
    }
    long expected = -1;
    if (body_at && !strncmp(head, "HTTP/1.", 7) && !strncmp(head + 9, "200", 3)) {
        for (char *line = head; line && line < head + body_at; line = strstr(line, "\r\n") ? strstr(line, "\r\n") + 2 : NULL)
            if (line + 16 < head + body_at && (line[0] | 32) == 'c' && (line[8] | 32) == 'l' && line[7] == '-' && line[14] == ':' && (line[13] | 32) == 'h') expected = atoi(line + 15); /* Content-Length */
    }
    if (expected <= 0 || expected > (1l << 30)) { head[have < 60 ? have : 60] = 0; printf("%s did not send the file (it said: %.40s)\n", host, head); close(fd); return NULL; }
    *room = ((size_t)expected + HOST_PAGE) & ~(HOST_PAGE - 1);
    uint8_t *body = mmap(NULL, *room, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (body == MAP_FAILED) { close(fd); return NULL; }
    size_t filled = have - body_at;
    memcpy(body, head + body_at, filled);
    int shown = -1;
    while (filled < (size_t)expected) {
        ssize_t got = read(fd, body + filled, (size_t)expected - filled);
        if (got <= 0) break;
        filled += (size_t)got;
        int percent = (int)(filled * 10 / (size_t)expected) * 10;
        if (percent != shown) { shown = percent; printf("  %d%%\n", percent); fflush(stdout); }
    }
    close(fd);
    if (filled != (size_t)expected) { printf("the download stopped early (%zu of %ld bytes)\n", filled, expected); munmap(body, *room); return NULL; }
    *size = filled;
    return body;
}
static unsigned unpacked_files, unpacked_folders, unpacked_links, unpack_failures;
static void not_written(const struct tar_entry *entry, const char *why)
{
    if (unpack_failures++ < 5) printf("  not written: %s%s: %s\n", entry->path, entry->type == '2' ? " (a link)" : entry->type == '5' ? " (a folder)" : "", why ? why : strerror(errno));
}
static int unpack_entry(const struct tar_entry *entry, void *unused)
{
    char guest[PATHN], host[PATHN];
    (void)unused;
    if (entry->type == '3' || entry->type == '4' || entry->type == '6') return 0; /* devices and pipes: the runner provides the ones programs use */
    { const char *name = entry->path[0] == '.' && entry->path[1] == '/' ? entry->path + 2 : entry->path;
      if (!strncmp(name, "ps5", 3) && (!name[3] || name[3] == '/')) return 0; } /* where the PS5's own files show through: never part of a system */
    if (snprintf(guest, sizeof guest, "/%s", entry->path[0] == '.' && entry->path[1] == '/' ? entry->path + 2 : entry->path) < (int)sizeof guest && device_kind(guest) != FD_PLAIN) return 0; /* a file standing where one of those is */
    if (snprintf(guest, sizeof guest, "/%s", entry->path) >= (int)sizeof guest || resolve(guest, host, 0, NULL) != 0) { not_written(entry, "its path cannot be followed"); return 0; }
    if (!strcmp(host, root)) return 0; /* "./" itself */
    if (strncmp(host, root, root_len) != 0 || host[root_len] != '/') { not_written(entry, "it would land outside the system's folder"); return 0; } /* through a link of the archive's own */
    if (entry->type == '5') { if (mkdir(host, (mode_t)entry->mode | 0700) != 0 && errno != EEXIST) not_written(entry, NULL); else unpacked_folders++; }
    else if (entry->type == '2') { unlink(host); if (link_make(entry->link, host) != 0) not_written(entry, NULL); else unpacked_links++; }
    else if (entry->type == '1') {
        char other[PATHN], other_host[PATHN];
        unlink(host);
        if (snprintf(other, sizeof other, "/%s", entry->link) >= (int)sizeof other || resolve(other, other_host, 0, NULL) != 0 || copy_file(other_host, host) != 0) not_written(entry, NULL);
        else unpacked_files++;
    } else {
        unlink(host);
        int fd = open(host, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        size_t done = 0;
        while (fd >= 0 && done < entry->size) { ssize_t put = write(fd, entry->data + done, entry->size - done); if (put <= 0) break; done += (size_t)put; }
        if (fd < 0 || done != entry->size || fchmod(fd, ((mode_t)entry->mode & 0777) | 0600) != 0) not_written(entry, NULL); else unpacked_files++;
        if (fd >= 0) close(fd);
    }
    return 0;
}
/* -i NAME|ARCHIVE ROOT: put a Linux root folder at ROOT, from a known distribution (fetched
 * and checked) or from a .tar.gz already on the console. */
static int install_root(const char *what, const char *folder)
{
    uint8_t *archive = NULL;
    size_t archive_size = 0, archive_room = 0;
    const char *label = what;
    struct stat st;
    snprintf(root, sizeof root, "%s", folder);
    root_len = strlen(root);
    while (root_len > 1 && root[root_len - 1] == '/') root[--root_len] = 0;
    if (root[0] != '/' || root_len < 2 || strstr(root, "/.")) { printf("lxrun: the root must be given by its full path\n"); return 2; }
    mkdir(root, 0755);
    if (stat(root, &st) != 0 || !S_ISDIR(st.st_mode)) { printf("lxrun: %s: cannot make this folder\n", root); return 1; }
    { char probe[PATHN]; snprintf(probe, sizeof probe, "%s/bin", root); if (lstat(probe, &st) == 0) { printf("lxrun: %s already holds a system (it has /bin); remove it first, or pick another folder\n", root); return 1; } }
    for (unsigned i = 0; i < sizeof known_roots / sizeof *known_roots; i++) {
        if (strcmp(what, known_roots[i].name)) continue;
        char hex[65];
        struct sha256 sum;
        label = known_roots[i].label;
        printf("Fetching %s from %s\n", label, known_roots[i].host); fflush(stdout);
        if (!(archive = fetch(known_roots[i].host, known_roots[i].path, &archive_size, &archive_room))) return 1;
        sha256_start(&sum); sha256_add(&sum, archive, archive_size); sha256_end(&sum, hex);
        if (strcmp(hex, known_roots[i].sha256)) { printf("lxrun: the file fetched is not the published one (SHA-256 %s); nothing was unpacked\n", hex); return 1; }
        printf("Checked: SHA-256 matches\n");
    }
    if (!archive) { /* a file on the console */
        int fd = open(what, O_RDONLY);
        if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < 20) { printf("lxrun: %s: neither a known system (alpine, ubuntu) nor a .tar.gz file\n", what); if (fd >= 0) close(fd); return 2; }
        archive_size = (size_t)st.st_size; archive_room = (archive_size + HOST_PAGE) & ~(HOST_PAGE - 1);
        archive = mmap(NULL, archive_room, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (archive == MAP_FAILED || fill(archive, archive_size, fd, 0) != 0) { printf("lxrun: %s: cannot be read\n", what); close(fd); return 1; }
        close(fd);
    }
    size_t data_at, unpacked;
    if (gzip_layout(archive, archive_size, &data_at, &unpacked) != 0 || !unpacked) { printf("lxrun: not a gzip file\n"); return 1; }
    size_t tar_room = (unpacked + HOST_PAGE) & ~(HOST_PAGE - 1);
    uint8_t *tar = mmap(NULL, tar_room, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (tar == MAP_FAILED || inflate_all(archive + data_at, archive_size - data_at - 8, tar, unpacked) != (long)unpacked) { printf("lxrun: the archive is damaged or too large\n"); return 1; }
    munmap(archive, archive_room);
    printf("Unpacking into %s\n", root); fflush(stdout);
    if (tar_walk(tar, unpacked, unpack_entry, NULL) != 0) { printf("lxrun: the archive is damaged\n"); return 1; }
    munmap(tar, tar_room);
    { /* name lookups: the public resolvers, unless the archive brought its own */
        char host[PATHN];
        if (resolve("/etc/resolv.conf", host, 1, NULL) == 0 && (stat(host, &st) != 0 || st.st_size == 0)) {
            int fd = open(host, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            static const char servers[] = "nameserver 1.1.1.1\nnameserver 8.8.8.8\n";
            if (fd >= 0) { write(fd, servers, sizeof servers - 1); close(fd); }
        }
    }
    printf("%s is in %s: %u files, %u folders, %u links%s\n", label, root, unpacked_files, unpacked_folders, unpacked_links, unpack_failures ? " (some entries could not be written)" : "");
    printf("Start it with: run <this program> -r %s\n", root);
    fflush(stdout);
    return unpack_failures ? 1 : 0;
}

/* -L FOLDER: the systems in it, one a line, with what each says it is and the room it takes. */
static uint64_t folder_size(const char *path)
{
    uint64_t total = 0;
    struct stat st;
    DIR *folder = opendir(path);
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        char inside[PATHN];
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..") || snprintf(inside, sizeof inside, "%s/%s", path, entry->d_name) >= (int)sizeof inside || lstat(inside, &st) != 0) continue;
        total += S_ISDIR(st.st_mode) ? folder_size(inside) : (uint64_t)st.st_blocks * 512;
    }
    if (folder) closedir(folder);
    return total;
}
static int list_roots(const char *parent)
{
    int found = 0;
    DIR *folder = opendir(parent);
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        char path[PATHN], text[2048] = "", label[80] = "";
        struct stat st;
        if (entry->d_name[0] == '.' || snprintf(path, sizeof path, "%s/%s", parent, entry->d_name) >= (int)sizeof path - 32 || lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        for (int at = 0; at < 2 && !label[0]; at++) { /* /etc/os-release is a link to the other in most systems, and links are files here */
            char file[PATHN + 32];
            snprintf(file, sizeof file, "%s%s", path, at ? "/etc/os-release" : "/usr/lib/os-release");
            int fd = open(file, O_RDONLY);
            ssize_t got = fd < 0 ? 0 : read(fd, text, sizeof text - 1);
            if (fd >= 0) close(fd);
            text[got > 0 ? got : 0] = 0;
            char *name = strstr(text, "PRETTY_NAME=");
            if (name) { name += 12; if (*name == '"') name++; snprintf(label, sizeof label, "%.*s", (int)strcspn(name, "\"\n"), name); }
        }
        if (!found++) printf("%-17s%9s  %s\n", "NAME", "SIZE", "SYSTEM");
        printf("%-17s%6llu MB  %s\n", entry->d_name, (unsigned long long)(folder_size(path) >> 20), label[0] ? label : "(incomplete)");
        fflush(stdout);
    }
    if (folder) closedir(folder);
    if (!found) printf("No Linux system is installed. Get one with: lx --install\n");
    return 0;
}
/* -R FOLDER: remove a system. Only one directly inside /data/ps5term/native, never through a
 * link, and never into another file system. */
static unsigned removed, not_removed;
static void remove_inside(const char *path, dev_t device)
{
    struct stat st;
    DIR *folder = opendir(path);
    if (!folder) { chmod(path, 0700); folder = opendir(path); }
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        char inside[PATHN];
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (snprintf(inside, sizeof inside, "%s/%s", path, entry->d_name) >= (int)sizeof inside || lstat(inside, &st) != 0 || st.st_dev != device) { not_removed++; continue; }
        if (S_ISDIR(st.st_mode)) { remove_inside(inside, device); if (rmdir(inside) != 0) not_removed++; }
        else if (unlink(inside) != 0) not_removed++; else removed++;
    }
    if (folder) closedir(folder);
}
static int remove_root(const char *path)
{
    static const char parent[] = "/data/ps5term/native/";
    struct stat st;
    const char *name = path + sizeof parent - 1;
    if (strncmp(path, parent, sizeof parent - 1) != 0 || !*name || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(name)) { printf("lxrun: only a system in %s can be removed\n", parent); return 2; }
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) { printf("lxrun: %s: no such system\n", name); return 1; }
    printf("Removing %s\n", name); fflush(stdout);
    for (int pass = 0; pass < 3; pass++) { not_removed = 0; remove_inside(path, st.st_dev); if (!not_removed) break; } /* again: a folder read while it shrinks can skip entries */
    if (rmdir(path) != 0) { printf("%u files removed, but not all of %s: %s\n", removed, path, strerror(errno)); return 1; }
    printf("%s is removed: %u files\n", name, removed);
    return 0;
}

/* For -d: a handler that ends the process with a status that says it ran. */
static void diag_exit(int sig, void *info, uint64_t *context) { (void)sig; (void)info; (void)context; _exit(42); }
/* -d FOLDER: what this console lets a loader-started program do, tried in FOLDER. */
static int diagnose(const char *folder)
{
    char one[PATHN], two[PATHN], text[64];
    struct stat st;
    snprintf(one, sizeof one, "%s/lxrun-test-file", folder); snprintf(two, sizeof two, "%s/lxrun-test-link", folder);
    printf("user %d, group %d, process %d\n", (int)getuid(), (int)getgid(), (int)getpid());
    int fd = open(one, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    printf("create a file: %s\n", fd >= 0 ? "yes" : strerror(errno));
    if (fd >= 0) close(fd);
    long r = sys3(57, "lxrun-test-file", two, 0);
    printf("symbolic link: %s", r == 0 ? "yes" : strerror((int)-r));
    if (r == 0) { ssize_t n = readlink(two, text, sizeof text - 1); printf(", read back %d bytes", (int)n); unlink(two); }
    printf("\n");
    r = sys3(9, one, two, 0);
    printf("hard link: %s\n", r == 0 ? "yes" : strerror((int)-r));
    if (r == 0) unlink(two);
    r = sys3(15, one, 01777, 0);
    printf("chmod 1777 on a file: %s", r == 0 ? "yes" : strerror((int)-r));
    if (stat(one, &st) == 0) printf(", mode now %o", (unsigned)st.st_mode);
    printf("\n");
    r = sys3(15, one, 04755, 0);
    printf("chmod 4755 on a file: %s", r == 0 ? "yes" : strerror((int)-r));
    if (stat(one, &st) == 0) printf(", mode now %o", (unsigned)st.st_mode);
    printf("\n");
    r = sys3(15, one, 0000, 0);
    fd = open(one, O_RDONLY);
    printf("read a mode-000 file: %s\n", fd >= 0 ? "yes" : strerror(errno));
    if (fd >= 0) close(fd);
    unlink(one);
    static const char *const devices[] = {"/dev/null", "/dev/zero", "/dev/urandom", "/dev/random", "/dev/tty", "/dev/console"};
    for (unsigned i = 0; i < 6; i++) { fd = open(devices[i], O_RDWR); printf("%s: %s\n", devices[i], fd >= 0 ? "opens" : strerror(errno)); if (fd >= 0) close(fd); }
    int ends[2] = {-1, -1};
    r = sys3(542, ends, 0, 0);
    printf("pipe2 by number: %ld (%d, %d)\n", r, ends[0], ends[1]);
    fd = (int)sys3(97, AF_INET, SOCK_STREAM, 0);
    printf("a TCP socket: %s\n", fd >= 0 ? "yes" : strerror(-fd));
    if (fd >= 0) close(fd);
    fd = (int)sys3(97, AF_INET, SOCK_DGRAM, 0);
    printf("a UDP socket: %s\n", fd >= 0 ? "yes" : strerror(-fd));
    if (fd >= 0) close(fd);
    fd = (int)sys3(97, AF_UNIX, SOCK_STREAM, 0);
    printf("a local socket: %s\n", fd >= 0 ? "yes" : strerror(-fd));
    if (fd >= 0) close(fd);
    struct statfs fs;
    if (statfs(folder, &fs) == 0) printf("%s is on %s (%s)\n", folder, fs.f_mntonname, fs.f_fstypename);
    /* is inherited memory a copy, or shared with the parent? */
    for (int kind = 0; kind < 2; kind++) {
        volatile uint8_t *page = mmap(NULL, HOST_PAGE, PROT_READ | PROT_WRITE | (kind ? PROT_EXEC : 0), MAP_ANON | MAP_PRIVATE, -1, 0);
        page[0] = 1;
        pid_t pid = fork();
        if (pid == 0) { page[0] = 2; _exit(0); }
        int status = 0; sys6(7, pid, (long)&status, 0, 0, 0, 0);
        printf("after a child wrote to inherited %s memory, the parent sees: %s\n", kind ? "writable+executable" : "plain", page[0] == 1 ? "its own (a copy)" : "the child's (shared)");
    }
    /* is it the forked process's first thread? compare a trap there with one in a thread the child starts */
    uint64_t cores[2] = {0, 0};
    sys6(487, 3, 1, -1, 16, (long)cores, 0); /* cpuset_getaffinity(which, thread, this one) */
    printf("this thread may run on cores: mask %llx\n", (unsigned long long)cores[0]);
    /* forked children: does a trap reach its handler; are they dependable with no handler involved; can
     * they collect a held-back signal themselves (sigtimedwait). 40 children each. */
    {
        long me = getpid();
        for (int kind = 0; kind < 3; kind++) {
            int fine = 0, died = 0, stuck = 0, odd = 0;
            for (int i = 0; i < 40; i++) {
                long child = fork();
                if (sys3(20, 0, 0, 0) != me) {
                    int ok = 1;
                    if (kind == 0) {
                        struct raw_sigaction action; memset(&action, 0, sizeof action);
                        action.handler = (void *)diag_exit; action.flags = 0x40 | 0x10;
                        sys3(416, SIGILL, &action, 0);
                        __asm__ volatile("ud2");
                        sys3(1, 1, 0, 0);
                    } else if (kind == 1) {
                        volatile char *block = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
                        for (int k = 0; k < 2000; k++) { block[(k * 509) & 0xfffff] = (char)k; if (sys3(20, 0, 0, 0) == me) ok = 0; }
                    } else {
                        uint32_t hold[4] = {1u << (SIGUSR1 - 1), 0, 0, 0};
                        sys3(340, 1, hold, 0); /* hold it back */
                        for (int k = 0; k < 20 && ok; k++) {
                            struct timespec none = {0, 0};
                            long self = 0;
                            sys3(432, &self, 0, 0); sys3(433, self, SIGUSR1, 0); /* thr_self, thr_kill */
                            if (sys6(345, (long)hold, 0, (long)&none, 0, 0, 0) != SIGUSR1) ok = 0;
                        }
                    }
                    sys3(1, ok ? 42 : 43, 0, 0);
                }
                int status = 0; long done = 0;
                for (int waited = 0; waited < 80 && done <= 0; waited++) { struct timespec nap = {0, 25000000}; done = sys6(7, child, (long)&status, WNOHANG, 0, 0, 0); if (done <= 0) nanosleep(&nap, NULL); }
                if (done <= 0) { stuck++; sys3(37, child, SIGKILL, 0); sys6(7, child, (long)&status, WNOHANG, 0, 0, 0); continue; }
                if ((status & 0x7f) == 0 && status >> 8 == 42) fine++; else if (status & 0x7f) died++; else odd++;
            }
            printf("40 forked children, %s: as expected %d, killed %d, stuck %d, other %d\n",
                   kind == 0 ? "a trap with a handler set" : kind == 1 ? "no signals at all" : "collecting their own signal 20 times", fine, died, stuck, odd);
            fflush(stdout);
        }
    }
    /* what forked children may do, six at a time; the parent holds nothing executable of its own */
    static const char *const what[] = {"map writable+executable", "write, then make executable", "run code inherited read+execute",
                                       "write to inherited writable+executable memory", "write to inherited plain memory next to code"};
    for (int test = 0; test < 5; test++) {
        uint8_t *code = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        uint8_t *both = test == 3 ? mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0) : NULL;
        if (code == MAP_FAILED || both == MAP_FAILED) { printf("children: %s: no memory\n", what[test]); continue; }
        memset(code, 0xc3, 1 << 20); /* ret */
        if (both) memset(both, 0xc3, 1 << 20);
        if (test == 2 || test == 4) mprotect(code, 1 << 19, PROT_READ | PROT_EXEC);
        printf("children: %s:", what[test]);
        fflush(stdout);
        for (int child = 0; child < 6; child++) {
            pid_t pid = fork();
            if (pid == 0) {
                int e = 0;
                if (test == 0) { void *p = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0); e = p == MAP_FAILED ? errno : 0; if (!e) { memset(p, 0xc3, 1 << 20); ((void (*)(void))p)(); } }
                if (test == 1) { uint8_t *p = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0); e = p == MAP_FAILED ? errno : 0;
                    if (!e) { memset(p, 0xc3, 1 << 20); e = mprotect(p, 1 << 20, PROT_READ | PROT_EXEC) ? errno : 0; if (!e) ((void (*)(void))p)(); } }
                if (test == 2) ((void (*)(void))code)();
                if (test == 3) { memset(both, 0xc3, 1 << 20); ((void (*)(void))both)(); }
                if (test == 4) { memset(code + (1 << 19), 1, 1 << 19); ((void (*)(void))code)(); }
                struct timespec nap = {1, 0}; nanosleep(&nap, NULL);
                _exit(e);
            }
        }
        for (int child = 0; child < 6; child++) { int status = 0; sys6(7, -1, (long)&status, 0, 0, 0, 0); printf(" %s", (status & 0x7f) ? "killed" : (status >> 8) ? strerror(status >> 8) : "ok"); if (status & 0x7f) printf("(%d)", status & 0x7f); }
        printf("\n");
        munmap(code, 1 << 20); if (both) munmap(both, 1 << 20);
    }
    /* the same across processes: this one keeps 1 MB, six children each ask for 1 MB */
    void *mine = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
    printf("with six children, each asking for 1 MB writable+executable (parent has %s):", mine == MAP_FAILED ? "none" : "1 MB");
    fflush(stdout);
    for (int child = 0; child < 6; child++) {
        pid_t pid = fork();
        if (pid == 0) {
            void *p = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
            int e = errno;
            if (p != MAP_FAILED) memset(p, 0x90, 1 << 20);
            struct timespec nap = {1, 0}; nanosleep(&nap, NULL);
            _exit(p == MAP_FAILED ? e : 0);
        }
    }
    for (int child = 0; child < 6; child++) { int status = 0; long pid = sys6(7, -1, (long)&status, 0, 0, 0, 0); printf(" %ld:%s", pid, (status & 0x7f) ? "killed" : (status >> 8) ? strerror(status >> 8) : "ok"); if (status & 0x7f) printf("(%d)", status & 0x7f); }
    printf("\n");
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv)
{
    first_thread.stack_top = thunk_stack + sizeof thunk_stack - 64;
    set_gs(&first_thread);
    first_thread.host = first_thread.guest = get_fs();
    first_thread.tid = getpid();
    trace = getenv("LXRUN_TRACE") != NULL;
    int arg = 1;
    for (; arg < argc && argv[arg][0] == '-' && argv[arg][1]; arg++) {
        if (!strcmp(argv[arg], "-t")) trace = 2; /* list every system call */
        else if (!strcmp(argv[arg], "-m") && arg + 1 < argc) pool_limit = (size_t)atoi(argv[++arg]); /* MB of memory kept for programs' code */
        else if (!strcmp(argv[arg], "-x") && arg + 1 < argc) { /* a line for every program that ends badly (a PS5 path) */
            int file = open(argv[++arg], O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
            exit_log = file < 0 ? -1 : fcntl(file, F_DUPFD, 903);
            if (file >= 0) close(file);
        }
        else if (!strcmp(argv[arg], "-T") && arg + 1 < argc) { /* ...into a file (a PS5 path), whatever the program does with its own output */
            int file = open(argv[++arg], O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666), copy = file < 0 ? -1 : fcntl(file, F_DUPFD, 902);
            if (file >= 0) close(file);
            if (copy < 0) { say("lxrun: cannot write %s\n", argv[arg]); return 2; }
            say_fd = copy; trace = 2;
        }
        else if (!strcmp(argv[arg], "-s")) collected_signals = 1; /* the first process, too, collects its signals itself */
        else if (!strcmp(argv[arg], "-i") && arg + 2 < argc) return install_root(argv[arg + 1], argv[arg + 2]);
        else if ((!strcmp(argv[arg], "-L") || !strcmp(argv[arg], "-R")) && arg + 1 < argc) { int status = argv[arg][1] == 'L' ? list_roots(argv[arg + 1]) : remove_root(argv[arg + 1]); fflush(NULL); return status; }
        else if (!strcmp(argv[arg], "-k") && arg + 1 < argc) { /* end processes of ours that are stuck on a core they may not use */
            uint64_t cores[2] = {0, 0};
            sys6(487, 3, 1, -1, 16, (long)cores, 0);
            for (int i = arg + 1; i < argc; i++) {
                int pid = atoi(argv[i]);
                if (pid <= 1) continue;
                long moved = sys6(488, 3, 2, pid, 16, (long)cores, 0), ended = sys3(37, pid, SIGKILL, 0);
                printf("%d: back to its cores %s, ended %s\n", pid, moved == 0 ? "yes" : "no", ended == 0 ? "yes" : "no");
            }
            return 0;
        }
        else if (!strcmp(argv[arg], "-d") && arg + 1 < argc) return diagnose(argv[arg + 1]);
        else if (!strcmp(argv[arg], "-D") && arg + 1 < argc) { /* the same, written to FOLDER/lxrun-diagnosis.txt */
            char name[PATHN];
            snprintf(name, sizeof name, "%s/lxrun-diagnosis.txt", argv[arg + 1]);
            int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0) { perror(name); return 1; }
            fflush(stdout); dup2(fd, 1);
            return diagnose(argv[arg + 1]);
        }
        else if (!strcmp(argv[arg], "-r") && arg + 1 < argc) {
            struct stat st;
            snprintf(root, sizeof root, "%s", argv[++arg]);
            root_len = strlen(root);
            while (root_len > 1 && root[root_len - 1] == '/') root[--root_len] = 0;
            if (root[0] != '/' || root_len < 2 || strstr(root, "/.") || stat(root, &st) != 0 || !S_ISDIR(st.st_mode)) {
                fprintf(stderr, "lxrun: %s: the root must be a folder, given by its full path\n", argv[arg]); return 2;
            }
        } else if (!strcmp(argv[arg], "--")) { arg++; break; }
        else break;
    }
    if (arg >= argc && !root_len) {
        fprintf(stderr, "usage: lxrun [-t] [-r ROOT] PROGRAM [ARGUMENTS]\n"
                        "       lxrun -i alpine ROOT      (fetch and unpack a system; or -i FILE.tar.gz ROOT)\n"
                        "  runs an x86-64 Linux program; with -r, ROOT is its \"/\" and the PS5's files are under /ps5\n");
        return 2;
    }
    if (trace) say("[lxrun: started]\n");
    my_pid = getpid();
    pool_start();
    if (trace) say("[lxrun: code memory: %zu MB, and %zu MB at 0x200000]\n", pools[0].pages * HOST_PAGE >> 20, pools[1].pages * HOST_PAGE >> 20);
    group_leader = setpgid(0, 0) == 0 || getpgrp() == my_pid;
    if (trace) say("[lxrun: process %d, group leader %d]\n", my_pid, group_leader);
    terminal_start();
    process_start();
    if (process) process->terminal = my_terminal;
    if (trace) say("[lxrun: terminal %s]\n", terminal ? "kept in memory" : "none");
    char *shell[] = {"/bin/sh", "-l", NULL};
    char **program = arg < argc ? argv + arg : shell;
    static char *environment[64];
    int count = 0;
    if (root_len) {
        char here[PATHN];
        snprintf(here, sizeof here, "%s/ps5", root); mkdir(here, 0755);
        snprintf(here, sizeof here, "%s/dev", root); mkdir(here, 0755);
        static const char *const devices[] = {"null", "zero", "urandom", "random", "tty"}; /* names to list; opening them is answered here */
        for (unsigned i = 0; i < 5; i++) { snprintf(here, sizeof here, "%s/dev/%s", root, devices[i]); int fd = open(here, O_WRONLY | O_CREAT, 0666); if (fd >= 0) close(fd); }
        snprintf(here, sizeof here, "%s/tmp", root); mkdir(here, 0777);
        snprintf(here, sizeof here, "%s/proc", root); mkdir(here, 0755);
        if (arg >= argc) { snprintf(here, sizeof here, "%s/root", root); if (chdir(here) != 0) chdir(root); }
        if (getcwd(here, sizeof here)) to_guest(here, gcwd);
        static char pwd[PATHN + 8];
        environment[count++] = "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
        environment[count++] = "HOME=/root"; environment[count++] = "USER=root"; environment[count++] = "LOGNAME=root";
        environment[count++] = "SHELL=/bin/sh"; environment[count++] = "TERM=xterm-256color"; environment[count++] = "LANG=C.UTF-8";
        snprintf(pwd, sizeof pwd, "PWD=%s", gcwd); environment[count++] = pwd;
        /* (not LINES and COLUMNS: a program asks the terminal, and some believe these over it, which is wrong on a pseudo-terminal) */
    } else {
        /* The values PS5Term's launcher sets, asked for by name (the PS5's start-up code
         * does not hand main an environment list). */
        static const char *const names[] = {"PATH", "HOME", "TERM", "TERMINFO", "COLUMNS", "LINES", "PWD"};
        static char values[7][300];
        for (unsigned i = 0; i < 7; i++) {
            const char *value = getenv(names[i]);
            if (!value && i == 0) value = "/usr/bin:/bin";
            if (!value) continue;
            snprintf(values[i], sizeof values[i], "%s=%s", names[i], value);
            environment[count++] = values[i];
        }
    }
    environment[count] = NULL;
    fflush(NULL);
    host_fs = guest_fs = get_fs();
    if (trace) say("[lxrun: thread pointer %llx]\n", (unsigned long long)host_fs);
    probe_context();
    host_action(SIGILL, (void *)on_trap);
    host_action(SIGSEGV, (void *)on_fault); host_action(SIGBUS, (void *)on_fault); host_action(SIGFPE, (void *)on_fault);
    host_action(SIGSYS, (void *)on_fault); host_action(SIGTRAP, (void *)on_fault);
    for (int lx = 1; lx < 32; lx++) if (to_bsd[lx] && forwarded(to_bsd[lx])) sync_action(lx);
    if (trace) say("[lxrun: handlers set]\n");
    long r = -2;
    if (strchr(program[0], '/')) r = lx_exec(program[0], program, environment);
    else { /* a bare name: looked for along PATH, as a shell would */
        const char *path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
        for (int i = 0; environment[i]; i++) if (!strncmp(environment[i], "PATH=", 5)) path = environment[i] + 5;
        while (*path && r == -2) {
            char candidate[PATHN];
            size_t length = strcspn(path, ":");
            if (length && snprintf(candidate, sizeof candidate, "%.*s/%s", (int)length, path, program[0]) < (int)sizeof candidate) r = lx_exec(candidate, program, environment);
            path += length; if (*path == ':') path++;
        }
    }
    say("lxrun: %s: %s\n", program[0], r == -2 ? "not found" : r == -8 ? "not an x86-64 Linux program" : r == -13 ? "not a file" : "cannot be started");
    terminal_end();
    fflush(NULL);
    _exit(r == -2 ? 127 : 126); /* not by returning: the library's way out does not survive the code memory reserved above */
}
