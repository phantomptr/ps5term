# lxrun: Linux programs on the PS5's own CPU (experimental)

`lxrun` runs **x86-64 Linux programs directly on the PS5's processor**, with no emulator. It is
a PS5 program itself, started the way PS5Term's `run` command starts any PS5 program. With a
folder that holds a Linux system, that system's shell, package manager and programs run from
it at native speed.

In PS5Term's own shell (the `1 console` tab) the `lx` command does the wiring:

```text
/data$ lx --install          fetch Alpine Linux 3.25 (x86-64, about 4 MB) and unpack it
/data$ lx                    its shell
/data$ lx apk add python3    one command
```

or directly:

```text
/data$ run /data/ps5term/bin/lxrun.elf -i alpine /data/ps5term/native/alpine
/data$ run /data/ps5term/bin/lxrun.elf -r /data/ps5term/native/alpine /bin/sh -l
/data$ run /data/ps5term/bin/lxrun.elf /data/somewhere/a-static-linux-program
```

It needs what `run` needs: an ELF loader on port 9021.

## What was tried on a console

One console (CFI-1115A) at firmware 13.60, Alpine Linux 3.25.1 for x86-64:

- `lx --install`: fetched over HTTP, the SHA-256 checked against the one kept in `lxrun`,
  unpacked (84 files, 97 folders, 340 links).
- Alpine's own dynamically linked programs: `sh`, `ls`, `cat`, `wget`, `tar`.
- `apk update` (HTTPS) and `apk add bash curl python3 git`: 27 packages, 73 MiB, about 23
  seconds. `bash`, `python3` (3.14) and `git` start and work in simple use.
- Shell scripts with pipes, subshells, background jobs, `trap` and exit statuses.

Speed on that console, timed in whole seconds from inside the system:

| | |
|---|---|
| BusyBox shell loop, 5,000,000 steps | 21 s: about 238,000 steps a second (PS5Term's RISC-V Linux, an interpreter: about 5,600) |
| 10,000,000 system calls by the quickest path (`getpid`) | about 1 s |
| `dd bs=1`, 2,000,000 reads and writes on `/dev/zero` and `/dev/null` | about 1 s |
| SHA-256 of 1000 MB through a pipe | 10 s |
| Starting a program (`/bin/true`, 1000 times from a shell) | 24 s: about 24 ms each |

Starting a program is the slow part: each start walks the program's code again to find its
system calls. Keeping that result per file would remove most of it; it is not done.

Not tried: anything long-running, graphical or multi-threaded; other firmware; other
consoles; other distributions (see below).

## What does not work

- **Threads.** A program that starts a thread is told it cannot. Many programs never do;
  some (parts of Python, Git with several workers, Go programs) do.
- **Debian, Ubuntu, Fedora.** Only begun. A Debian 13 root unpacks (`lxrun -i FILE.tar.gz
  ROOT`) and its `bash`, `dpkg` and `apt-get --version` run, but `apt-get update` does not
  get through yet. Their C library (glibc) asks for more than Alpine's, threads included.
  `lx` itself only knows Alpine.
- **Signals in programs started by other programs** arrive when the program next makes a
  system call, not at once. A program in a tight loop with its own Ctrl+C handler notices
  late; one without a handler ends at once, as usual.
- **Links.** The PS5's `/data` has neither symbolic nor hard links. Under a root folder a
  symbolic link is kept as a small file and shown to programs as a link; a hard link becomes
  a copy. Looked at from outside (PS5Term's own shell, FTP), a link is a small file holding
  its target.
- **Owners and permissions.** Programs believe they are root; files really belong to the
  PS5 user the program runs as, and owner changes are accepted but not kept.
- **`/proc` and `/sys`** are empty, so `ps`, `top` and anything reading them show nothing.
- **Memory mapped from a file is a copy**: changes are not written back to the file.
- A program whose code is not laid out in the usual sections, or that makes code at run time
  in a process started by another, may not run.

## How it works

The program's code runs natively. Its system calls are Linux's, which the PS5's kernel would
misread, so they must not reach it. `lxrun` walks the code one instruction at a time
(`x86len.h`; looking for the two bytes of `syscall` alone would hit other instructions) and
turns each system call into a jump to a small stub, moving one or two neighbouring
instructions into the stub to make room. The stub saves the registers and enters `lxrun`,
which answers the call with the PS5's own calls and returns. Where nothing can be moved (the
next instruction is jumped to from elsewhere, say), the call becomes an illegal instruction
and a trap handler takes it instead.

Things about the PS5 that shape the code, all measured on firmware 13.60 (`lxrun -d FOLDER`
prints the first group for the console it runs on):

- The first process may map memory that is writable and executable. A process it forks may
  not, but can use what it inherited. So all code memory is reserved once at the start, and
  every program in every descendant is loaded into its own copy of that reservation.
- In a forked process the kernel does not reliably run a signal handler: a first delivery
  ends the process instead roughly once in ten, more under load, while everything without
  a handler is dependable. Hence the jumps instead of traps, and forked processes collecting
  their own signals (`sigtimedwait`) at each system call.
- The context a trap handler is given keeps the interrupted code's vector registers, thread
  pointer and signal mask; the handler itself starts with fresh vector registers.
- The thread pointer must be read and set through the kernel (`sysarch`): the instructions
  for it work on some CPU cores and trap on others.
- Memory comes in 16 KiB pages; Linux programs assume 4 KiB. Requests that do not line up
  are answered inside memory that is already mapped.
- A `run` program's three standard descriptors cannot be closed, only replaced.
- Several library functions the SDK declares are not there on the console, and one missing
  function stops a program from loading without a word. `lxrun` makes all but the plainest
  PS5 calls by number.

## Building

`bash tools/build-native-linux.sh` in the Linux build container builds
`build/native-linux/lxrun.elf` with the pinned PS5 payload SDK and copies it to
`assets/backend/lxrun.elf`, from where the app's build packages it. `x86len.h` (instruction
lengths) and `unpack.h` (SHA-256, gzip, tar) are plain C and can be compiled and tested on
any machine.
