# lxrun: Linux programs on the PS5's own CPU (experimental)

`lxrun` runs a **static x86-64 Linux program** directly on the PS5's processor, with no
emulator. It is a PS5 program itself, started with PS5Term's `run` command:

```text
/data$ run /data/linux/lxrun.elf /data/linux/busybox sh -c 'echo $((6*7))'
42
```

It needs what `run` needs: an ELF loader on port 9021. It is not part of the app package
yet; build it with `bash tools/build-native-linux.sh` (Linux build container) and copy
`build/native-linux/lxrun.elf` and a static Linux program to the console.

## How it works

The program's code runs natively. Its system calls are Linux's, which the PS5's kernel would
misread, so when the program is loaded every `syscall` instruction is replaced with an
illegal instruction. The trap handler reads the request from the saved registers, answers it
with the PS5's own calls, and jumps back into the program itself (it does not return through
the kernel, which would put back the thread pointer the program just set).

Three things about the PS5 shape the code, all measured on firmware 13.60:

- A loader-started process can map memory that is writable and executable, and can make raw
  system calls from it.
- The thread pointer must be read and set through the kernel (`sysarch`). The user-mode
  instructions for it work on some CPU cores and trap on others.
- Memory comes in 16 KiB pages; Linux programs assume 4 KiB. Requests that do not line up
  are answered inside memory that is already mapped.

## What runs today

Tested with Alpine's `busybox-static` 1.37.0 (x86-64, musl): `echo`, `uname -a`, `ls -la`,
`sha256sum` (the digest matches one computed elsewhere), `dd` of 500 MB, and `sh -c` with
arithmetic and loops.

Speed, same console, same BusyBox shell loop (`i=$((i+1))` in a `while`):

| | Steps | Time | Steps a second |
|---|---|---|---|
| PS5Term's RISC-V Linux (interpreter) | 200,000 | 36 s | about 5,600 |
| `lxrun` (native) | 2,000,000 | 9 s | about 220,000 |

About 40 times faster (times are to the second). Writing 500 MB took 4.0 s and hashing it
with SHA-256 about 7 s.

## What does not work yet

- **One process, one thread.** No `fork`, `exec`, `clone`, pipes or signals for the program,
  so a shell can run its built-in commands but not start other programs.
- **Static programs only.** No dynamic loader, so no ordinary distribution binaries yet.
- **A small set of system calls** (files, directories, memory, time, a few identity calls).
  Anything else answers "not implemented"; `-t` lists every call as it is made.
- **No terminal.** Programs see a pipe, as with every `run` program.
- **Loading is by pattern.** The byte pair of a `syscall` instruction can also occur inside
  another instruction or in data placed in a code segment; such a place would be damaged.
  It has not happened with BusyBox. A real fix decodes instructions or rewrites call sites.
- Tried on one console (CFI-1115A) at firmware 13.60 only.

## Where it could go

A dynamic loader and `fork`/`exec` (the PS5 process can `fork`) would let an unmodified
x86-64 distribution userland (Debian, Fedora, Alpine) run natively from a folder, the way
PS5Term's RISC-V environments do today. Replacing traps with direct calls would make system
calls cheaper.
