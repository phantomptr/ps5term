# Running code natively: what a loader-started process can do

Date: 2026-12-21. Console: PS5 (CFI-1115A), firmware 13.60. One console, one firmware:
treat every line as true there and unknown elsewhere.

## Why

Linux in PS5Term runs in a RISC-V interpreter inside the app. It is safe and complete, and
slow. The question was whether anything on the PS5 can run other code at the CPU's own
speed, which needs memory that is both written by the program and executed.

## Two kinds of process

| | The PS5Term app | A program started with `run` |
|---|---|---|
| How it starts | Installed app, the PS5's app sandbox | PS5Term sends it to the ELF loader on port 9021 |
| Files it sees | `/data`, `/app0`, USB and extended storage; no `/user`, `/system` | The same view of `/user/app`: not readable |
| `statfs` (free space) | Refused (EPERM) | Works |
| CPU temperature | Not reported | Works |
| Other processes | Sees only itself | Not tested |

## What was tried in a `run` program

Two small test programs, built with the PS5 payload SDK, printed each step. Results:

| Step | Result |
|---|---|
| `mmap` with read, write and execute together | Works; code copied in ran and returned the expected value |
| `mmap` read/write, then `mprotect` to read/execute | Works; the code ran |
| A raw `syscall` instruction in that memory (`getpid`) | Works; returned the process id |
| `pthread_create` and join | Works |
| `fork`, child exits, parent `waitpid` | Works; exit status delivered |
| `SIGILL` handler for an illegal instruction | The handler runs. The SDK header's `mcontext` fields are 0x40 bytes off on this firmware (see the follow-up for the real places). |
| `sceKernelJitCreateSharedMemory` and its alias | Both calls succeed and both views map, but the test mapped them at one address, so it proves nothing either way. Not needed given the plain `mmap` result. |

## What it means

- An emulator with a just-in-time translator can run as a `run` program. That is the
  ordinary way to make a guest many times faster than an interpreter.
- Programs built for x86-64 Linux could run directly on the PS5's CPU in such a process, with
  a layer that answers their Linux system calls using the PS5's. Their code would run at full
  speed; only system calls cost extra. The open part is catching those calls: a Linux
  `syscall` instruction reaches the PS5 kernel with the wrong meaning, so each one has to be
  replaced or trapped first. Trapping needs the saved-register layout (above); replacing
  needs a rewriting loader.
- A small helper started the same way could give the app what its sandbox refuses (free
  space, temperatures).

## Follow-up, the same day: a Linux program running natively

`tooling/native-linux/lxrun.c` does the second point above for static programs. It loads an
x86-64 Linux program into a `run` process, replaces its `syscall` instructions with a
trapping one, and answers each trap with the PS5's own calls. Three more facts came out of
making it work:

- The saved registers in the signal context are in FreeBSD's order, 0x40 bytes further in
  than the SDK header says (`rdi` at +0x48, `rip` at +0xe0).
- The kernel keeps its own record of the thread pointer and reloads it when it re-enters the
  program after a trap, and the user-mode instructions for it (`rdfsbase`, `wrfsbase`) trap
  on some CPU cores. So the pointer is set with `sysarch`, and the handler resumes the
  program itself instead of returning through the kernel.
- Memory is mapped in 16 KiB pages; Linux programs assume 4 KiB.

Result with Alpine's static BusyBox: `echo`, `uname`, `ls -la`, `sha256sum` (correct digest),
`dd` of 500 MB and shell loops run. The same shell loop is about 40 times faster than in
PS5Term's RISC-V Linux on the same console (about 220,000 against 5,600 steps a second).
Limits are in `tooling/native-linux/README.md`: one process, static programs, few system
calls.

## What it does not show

- The probes above ran no Linux program; the follow-up ran one static program (BusyBox).
  Dynamic programs, several processes and a terminal are not shown.
- It needs an ELF loader on port 9021, as `run` does. Without one, only the app's own
  interpreter is available.
- Other firmware, other loaders and the PS5 Pro were not tried.

## Later the same day: what the runner became

The spike grew into `tooling/native-linux/lxrun.c` and the `lx` command; its README lists what
runs and what does not. The measurements that changed the design, beyond those above:

- Forked processes cannot map new executable memory (neither writable+executable at once,
  nor by making plain memory executable), but can write to and run inherited executable
  memory, which is a private copy. One exception was seen: now and then a single forked
  child was allowed.
- In forked processes the kernel does not reliably run a signal handler. With a handler set,
  a trap or a signal ended the process instead in 5% to 50% of first deliveries, varying
  with what else the console was doing; a new thread, a separate signal stack, writing the
  stack first, or keeping to one CPU core made no difference. Children that never ran a
  handler were dependable (150 of 150), and so was taking held-back signals with
  `sigtimedwait` (150 of 150, 20 signals each).
- Trapping on every system call (the first design) therefore only works in the first
  process. Rewriting system calls into jumps needs real instruction boundaries: in Alpine's
  dynamically linked BusyBox all five occurrences of the `syscall` byte pair are parts of
  other instructions.
- The process's threads may only run on some cores (mask 0xea00 here); a child told to keep
  to another core never runs again and cannot be ended.
- `/data` is a nullfs mount without symbolic or hard links; the three descriptors a `run`
  program starts with cannot be closed; `faccessat` and the close-on-exec form of
  duplicating a descriptor do not exist; `pipe2` by number fails.
