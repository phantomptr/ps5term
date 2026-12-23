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
/data$ lx --install ubuntu   Ubuntu Base 24.04 (about 30 MB)
/data$ lx --install debian   Debian 13 (about 30 MB; fetched with Alpine's tools, so Alpine first)
/data$ lx --install fedora   Fedora 43 (about 66 MB; also needs Alpine first)
/data$ lx --list             what is installed, and its size
/data$ lx --remove ubuntu    delete that system (asks first)
/data$ lx --in ubuntu        that system's shell; lx --in ubuntu apt-get update for one command
```

or directly:

```text
/data$ run /data/ps5term/bin/lxrun.elf -i alpine /data/ps5term/native/alpine
/data$ run /data/ps5term/bin/lxrun.elf -r /data/ps5term/native/alpine /bin/sh -l
/data$ run /data/ps5term/bin/lxrun.elf /data/somewhere/a-static-linux-program
```

It needs what `run` needs: an ELF loader on port 9021.

Commands of PS5Term's shell that are programs from the Alpine system, started with what they
need (each fetches its package the first time):

```text
/data$ bash                  Bash, in the folder you are in (the PS5's files are under /ps5)
/data$ web                   a terminal in a browser: prints http://ADDRESS:7681, a user and a password
/data$ share /data/homebrew  that folder as a network drive on port 8080, with a password (WebDAV, which Finder can connect to)
/data$ mosh                  starts a Mosh server and prints the command for your computer
/data$ tailscale up          signs this console in to your Tailscale network (prints a link)
/data$ lx --export debian /data/debian.tar.gz     a whole system as one file
/data$ lx --import work /data/debian.tar.gz       ...and back, under a name of your own: lx --in work
```

`web` and `share` make a new password each time they start. Neither is encrypted, and both
answer on every network the console is on: anyone who can see the traffic can read the
password, and with it gets a shell that can reach every file on the console (`web`) or can
read, change and delete what is in the shared folder (`share`). Use them on your own network,
and stop them with Ctrl+C when done.

`mosh` leaves its server running until its session ends, or a minute passes with nobody
connecting. `tailscale` leaves its service running; `tailscale stop` ends it. Its sign-in is
kept in that Alpine system (`/var/lib/tailscale`), and `lx --export` leaves it out.

`lx --export` needs the Alpine system (it packs with Alpine's tools), will not write over an
existing file, and puts everything else in that system into the file: saved keys and shell
history too. A name for `--import` is up to 16 small letters, digits and dashes.

These commands, `games --all` and `launch` start a program in the tab, as `run` does: they
work in PS5Term's own tabs, not over SSH, and not with `|` or `>`.

## What was tried on a console

One console (CFI-1115A) at firmware 13.60.

Alpine Linux 3.25.1:

- `lx --install`: fetched over HTTP, the SHA-256 checked against the one kept in `lxrun`,
  unpacked (84 files, 97 folders, 340 links).
- `apk update` (HTTPS) and `apk add bash curl python3 git nano htop`. `nano` full screen with
  saving; Ctrl+C on a running command; `curl`; a Git commit; SQLite from Python.
- Shell scripts with pipes, subshells eight deep, background jobs, `trap` and exit statuses.
- Threads, in Python 3.14: sixteen threads sharing a counter (640,000 steps, none lost), a
  thread pool hashing, threads writing files at once, threads starting other programs, a
  socket pair between threads, timed waits.

Debian 13, Ubuntu 24.04 and Fedora 43 (their C library is glibc):

- Debian and Ubuntu: `apt-get update` with its signature checks, and `apt-get install` of
  packages with their set-up scripts (`file`, `python3-minimal`). Python with a thread there.
- Fedora: `bash`, `rpm -q`, and `dnf install file` (a download, an upgrade of one package and
  an install of another).

Speed on that console, timed in whole seconds from inside the system:

| | |
|---|---|
| BusyBox shell loop, 5,000,000 steps | 20 s: about 250,000 steps a second (PS5Term's RISC-V Linux, an interpreter: about 5,600) |
| 10,000,000 system calls by the quickest path (`getpid`) | about 1 s |
| `dd bs=1`, 3,000,000 reads and 3,000,000 writes on `/dev/zero` and `/dev/null` | about 1 s |
| SHA-256 of 1000 MB through a pipe | 9 s |
| Starting a program (`/bin/true`, 1000 times from a shell) | 6 s: about 6 ms each |

Servers and terminals, from a Mac on the same network:

- `ttyd` (the `web` command): a browser-style session over its WebSocket: prompt, commands,
  a window resize, Ctrl+C on a running command.
- `mosh-server` with the Mac's `mosh-client`: a shell, `tty` naming the pseudo-terminal, Ctrl+C.
- `dufs` (the `share` command): read, upload, list, make a folder, move and delete over WebDAV.
- `tmux`: a detached session, keys sent to it, its screen read back.
- Tailscale: its service (in the mode that needs no network driver), `tailscale up` as far
  as the sign-in link, and its network check. Signing in, and reaching the console through
  Tailscale, were not tried.
- `ps`, `top`, `free`, `pgrep` and `pkill`; `select`, `signalfd`, waiting for a child and
  `exec` from a thread, each with signals arriving meanwhile (a Python test).
- A C program compiled on the console with `gcc`, crashing on purpose: the report named the
  right function offsets for the crash and its three callers.

Not tried: anything graphical or running for hours; other firmware; other consoles.

## What does not work, or not as on Linux

- **Memory for code is fixed when `lxrun` starts** (256 MB, `-m MB` for more). Every program
  started inside gets its own copy of that reservation and the PS5 counts them all against
  one budget, used or not: with 1024 MB a package manager with a dozen helpers ran out of
  memory, with 512 MB it did not. A program with more code than the amount kept is refused
  with a message that names `-m`.
- **A program replaced by one of its threads** (`exec` from a thread) works in every program but
  the first one `lxrun` starts. Its other threads stay suspended until the process ends.
- **Signals in programs started by other programs** arrive when the program next makes a
  system call, not at once: a program in a tight loop with its own Ctrl+C handler notices
  late (one without a handler ends at once, as usual). A program waiting in `epoll`, `poll`, `select`, a sleep
  or for a child is woken for them; one waiting in a plain read on a pipe or socket is not,
  and notices when that wait ends.
- **Links.** The PS5's `/data` has neither symbolic nor hard links. Under a root folder a
  symbolic link is kept as a small file and shown to programs as a link; a hard link becomes
  a copy. Looked at from outside (PS5Term's own shell, FTP), a link is a small file holding
  its target.
- **Owners and permissions.** Programs believe they are root; files really belong to the
  PS5 user the program runs as, and owner changes are accepted but not kept.
- **`/proc` holds the basics**: the processes started from the same `lx` (so `ps`, `top`,
  `pgrep` and `pkill` work on those), memory, uptime and a few more files. Total memory, free
  memory and load are fixed figures, and one CPU is shown. No `maps`, `environ` or `net`.
  `/sys` is empty.
- **Pseudo-terminals are the runner's own** (the PS5 has none): `/dev/ptmx` and `/dev/pts/N`
  work for the program that opens the master and the programs it starts, which is how
  `ttyd`, `mosh-server`, `tmux`, `script` and Python's `pty` use them. Another program cannot
  open `/dev/pts/N` by name.
- **The network as Linux describes it** is a loopback and one interface, `eth0`, with the
  console's address; changes are not announced. An epoll descriptor is not handed down to a
  forked process.
- **A local socket with a name** is kept in the PS5's `/system_tmp/lxrun` with a stand-in file at
  the path the program gave (the PS5's `/data` cannot hold one).
- **Memory mapped from a file is a copy**: changes are not written back to the file.
- **Other systems.** `lx` knows Alpine, Ubuntu, Debian and Fedora; any other system's root
  archive can be unpacked with `lxrun -i FILE.tar.gz ROOT` and started with `-r ROOT`.
- A program that makes code at run time (a JIT) in a process started by another may not run.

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
- There are no pseudo-terminals (`posix_openpt`: no such call), no socket files on `/data`
  ("not supported"; `/system_tmp` takes them), and kqueue is there: epoll and timer
  descriptors are built on it.
- Reserving plain memory is not counted until it is used (8 GB in each of twelve processes
  was fine); only memory that may hold code is counted in full for every process.
- Several library functions the SDK declares are not there on the console, and one missing
  function stops a program from loading without a word. `lxrun` makes all but the plainest
  PS5 calls by number.

## Building

`bash tools/build-native-linux.sh` in the Linux build container builds
`build/native-linux/lxrun.elf` with the pinned PS5 payload SDK and copies it to
`assets/backend/lxrun.elf`, from where the app's build packages it. `x86len.h` (instruction
lengths) and `unpack.h` (SHA-256, gzip, tar) are plain C and can be compiled and tested on
any machine.
