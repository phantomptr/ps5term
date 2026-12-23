/* PS5Term - lxrun: the text of the /proc files that programs read (ps, top, free, uptime).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The PS5 has no /proc. lxrun keeps a table of the processes started from it and makes these
 * files up when they are opened. This part only turns facts into text and paths into parts:
 * plain C, tested on any machine (tests/native-linux). */
#ifndef PS5TERM_PROCFS_H
#define PS5TERM_PROCFS_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct proc_facts {
    int pid, parent, group, session, terminal, foreground, threads; /* terminal: Linux device number, 0 for none */
    char state;                /* R, S, T, Z */
    char name[16];             /* the program's file name, cut to 15 */
    char command[512];         /* its arguments, each ended by a 0 */
    int command_size;
    uint64_t started, used;    /* hundredths of a second: when (since the console started), and of the CPU */
    uint64_t resident;         /* bytes */
};
struct proc_system { uint64_t uptime, used, total, available; int processes, running; int64_t now; }; /* hundredths of a second; bytes; seconds */

/* What a path under /proc names. */
enum proc_node { PROC_NONE, PROC_ROOT, PROC_SYS, PROC_SYS_KERNEL, PROC_PROCESS, PROC_FDS, /* folders up to here */
                 PROC_EXE, PROC_CWD, PROC_TOP, PROC_FD, /* links up to here */
                 PROC_CMDLINE, PROC_COMM, PROC_STAT, PROC_STATM, PROC_STATUS,
                 PROC_CPUINFO, PROC_MEMINFO, PROC_UPTIME, PROC_LOADAVG, PROC_VERSION, PROC_SYSTEM, PROC_FILESYSTEMS, PROC_MOUNTS,
                 PROC_OSRELEASE, PROC_OSTYPE, PROC_HOSTNAME, PROC_PID_MAX };
static const char *const proc_root_names = "cpuinfo\0meminfo\0uptime\0loadavg\0version\0stat\0filesystems\0mounts\0";
static const char *const proc_process_names = "cmdline\0comm\0stat\0statm\0status\0mounts\0exe\0cwd\0root\0";
static const char *const proc_kernel_names = "osrelease\0ostype\0hostname\0pid_max\0";

static inline int proc_number(const char **at) /* digits up to a "/" or the end; -1 if it is anything else */
{
    int value = 0, digits = 0;
    const char *p = *at;
    while (*p >= '0' && *p <= '9' && digits < 9) { value = value * 10 + (*p++ - '0'); digits++; }
    if (!digits || (*p && *p != '/')) return -1;
    *at = p;
    return value;
}
/* `path` has no "." or ".." or double slashes (it has been resolved). `number`: the
 * descriptor, for PROC_FD. */
static inline enum proc_node proc_parse(const char *path, int self, int *pid, int *number)
{
    static const struct { const char *name; enum proc_node node; } top[] = {
        {"cpuinfo", PROC_CPUINFO}, {"meminfo", PROC_MEMINFO}, {"uptime", PROC_UPTIME}, {"loadavg", PROC_LOADAVG}, {"version", PROC_VERSION},
        {"stat", PROC_SYSTEM}, {"filesystems", PROC_FILESYSTEMS}, {"mounts", PROC_MOUNTS}, {"sys", PROC_SYS}, {"sys/kernel", PROC_SYS_KERNEL},
        {"sys/kernel/osrelease", PROC_OSRELEASE}, {"sys/kernel/ostype", PROC_OSTYPE}, {"sys/kernel/hostname", PROC_HOSTNAME}, {"sys/kernel/pid_max", PROC_PID_MAX}},
      own[] = {{"cmdline", PROC_CMDLINE}, {"comm", PROC_COMM}, {"stat", PROC_STAT}, {"statm", PROC_STATM}, {"status", PROC_STATUS},
        {"mounts", PROC_MOUNTS}, {"exe", PROC_EXE}, {"cwd", PROC_CWD}, {"root", PROC_TOP}, {"fd", PROC_FDS}};
    *pid = *number = 0;
    if (strncmp(path, "/proc", 5) != 0 || (path[5] && path[5] != '/')) return PROC_NONE;
    if (!path[5] || !path[6]) return PROC_ROOT;
    path += 6;
    if (!strncmp(path, "self", 4) && (!path[4] || path[4] == '/')) { *pid = self; path += 4; }
    else if (*path >= '0' && *path <= '9') { if ((*pid = proc_number(&path)) <= 0) return PROC_NONE; }
    else {
        for (unsigned i = 0; i < sizeof top / sizeof *top; i++) if (!strcmp(path, top[i].name)) return top[i].node;
        return PROC_NONE;
    }
    if (!*path) return PROC_PROCESS;
    path++;
    if (!strncmp(path, "fd/", 3)) { path += 3; *number = proc_number(&path); return *number >= 0 && !*path ? PROC_FD : PROC_NONE; }
    for (unsigned i = 0; i < sizeof own / sizeof *own; i++) if (!strcmp(path, own[i].name)) return own[i].node;
    return PROC_NONE;
}
static inline int proc_is_folder(enum proc_node node) { return node >= PROC_ROOT && node <= PROC_FDS; }
static inline int proc_is_link(enum proc_node node) { return node >= PROC_EXE && node <= PROC_FD; }

/* The text of a file; its size. `p` may be NULL for the files that are not a process's. */
static inline size_t proc_text(enum proc_node node, const struct proc_facts *p, const struct proc_system *s, char *out, size_t room)
{
    unsigned long long tick = 100;
    int size = 0;
#define PUT(...) size = snprintf(out, room, __VA_ARGS__)
    if (!p && node >= PROC_CMDLINE && node <= PROC_STATUS) return 0;
    switch (node) {
    case PROC_CMDLINE: size = p->command_size < (int)room ? p->command_size : (int)room; memcpy(out, p->command, (size_t)size); return (size_t)size;
    case PROC_COMM: PUT("%s\n", p->name); break;
    case PROC_STAT: PUT("%d (%s) %c %d %d %d %d %d 0 0 0 0 0 %llu 0 0 0 20 0 %d 0 %llu %llu %llu 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n",
                        p->pid, p->name, p->state, p->parent, p->group, p->session, p->terminal, p->foreground, (unsigned long long)p->used, p->threads,
                        (unsigned long long)p->started, (unsigned long long)p->resident, (unsigned long long)p->resident / 4096); break;
    case PROC_STATM: PUT("%llu %llu 0 0 0 0 0\n", (unsigned long long)p->resident / 4096, (unsigned long long)p->resident / 4096); break;
    case PROC_STATUS: PUT("Name:\t%s\nState:\t%c (%s)\nTgid:\t%d\nPid:\t%d\nPPid:\t%d\nTracerPid:\t0\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\nVmSize:\t%8llu kB\nVmRSS:\t%8llu kB\nThreads:\t%d\n",
                          p->name, p->state, p->state == 'R' ? "running" : p->state == 'T' ? "stopped" : p->state == 'Z' ? "zombie" : "sleeping", p->pid, p->pid, p->parent,
                          (unsigned long long)p->resident / 1024, (unsigned long long)p->resident / 1024, p->threads); break;
    case PROC_CPUINFO: PUT("processor\t: 0\nvendor_id\t: AuthenticAMD\nmodel name\t: AMD Zen 2 (PlayStation 5)\ncpu cores\t: 1\nflags\t\t: fpu tsc cx8 cmov mmx fxsr sse sse2 pni ssse3 fma cx16 sse4_1 sse4_2 popcnt aes avx avx2\n\n"); break;
    case PROC_MEMINFO: PUT("MemTotal:       %8llu kB\nMemFree:        %8llu kB\nMemAvailable:   %8llu kB\nBuffers:               0 kB\nCached:                0 kB\nSwapTotal:             0 kB\nSwapFree:              0 kB\n",
                           (unsigned long long)s->total / 1024, (unsigned long long)s->available / 1024, (unsigned long long)s->available / 1024); break;
    case PROC_UPTIME: PUT("%llu.%02llu 0.00\n", s->uptime / tick, s->uptime % tick); break;
    case PROC_LOADAVG: PUT("0.00 0.00 0.00 %d/%d %d\n", s->running, s->processes, 0); break;
    case PROC_VERSION: PUT("Linux version 6.1.0-ps5term-native (PS5Term) #1\n"); break;
    case PROC_SYSTEM: { unsigned long long idle = s->uptime > s->used ? s->uptime - s->used : 0;
        PUT("cpu  %llu 0 0 %llu 0 0 0 0 0 0\ncpu0 %llu 0 0 %llu 0 0 0 0 0 0\nctxt 0\nbtime %lld\nprocesses %d\nprocs_running %d\nprocs_blocked 0\n",
            (unsigned long long)s->used, idle, (unsigned long long)s->used, idle, (long long)(s->now - (int64_t)(s->uptime / tick)), s->processes, s->running); break; }
    case PROC_FILESYSTEMS: PUT("nodev\tproc\n\text4\n"); break;
    case PROC_MOUNTS: PUT("/dev/root / ext4 rw 0 0\nproc /proc proc rw 0 0\n"); break;
    case PROC_OSRELEASE: PUT("6.1.0-ps5term-native\n"); break;
    case PROC_OSTYPE: PUT("Linux\n"); break;
    case PROC_HOSTNAME: PUT("ps5\n"); break;
    case PROC_PID_MAX: PUT("99999\n"); break;
    default: return 0;
    }
#undef PUT
    return size < 0 ? 0 : (size_t)size < room ? (size_t)size : room - 1;
}
/* One entry of a folder, as the PS5's getdirentries gives them (u32 number, u16 length, u8
 * type, u8 name length, name): the size used, 0 if there is no room. */
static inline size_t proc_entry(uint8_t *out, size_t room, const char *name, int type)
{
    size_t length = strlen(name), need = (8 + length + 1 + 3) & ~(size_t)3;
    uint32_t number = 1000;
    uint16_t size = (uint16_t)need;
    if (need > room || length > 255) return 0;
    for (const char *p = name; *p; p++) number = number * 31 + (uint8_t)*p;
    if (!number) number = 1;
    memcpy(out, &number, 4); memcpy(out + 4, &size, 2);
    out[6] = (uint8_t)type; out[7] = (uint8_t)length;
    memset(out + 8, 0, need - 8);
    memcpy(out + 8, name, length);
    return need;
}
#endif
