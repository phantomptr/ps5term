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
| `SIGILL` handler for an illegal instruction | The handler runs. Changing the saved registers through the SDK header's `mcontext` fields did not take effect (the instruction pointer read as 4), so the real layout differs from the header. Not solved. |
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

## What it does not show

- Nothing here ran a Linux program. These are the building blocks only.
- It needs an ELF loader on port 9021, as `run` does. Without one, only the app's own
  interpreter is available.
- Other firmware, other loaders and the PS5 Pro were not tried.
