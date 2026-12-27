# ps5tool: list installed titles and start one

`ps5tool` is a small PS5 program that comes with PS5Term. It does two things:

```text
/data$ run /data/ps5term/bin/ps5tool.elf games
CUSA00001  ps4    An Older Game
NPXS40001  other  A Console App
PPSA01234  ps5    The Game
/data$ run /data/ps5term/bin/ps5tool.elf launch PPSA01234
Starting PPSA01234 (The Game). The console switches to it, and may close PS5Term.
```

In PS5Term's shell the two are `games --all` and `launch TITLEID`; PS5Term puts the tool in
place itself.

> **Tried on one console** (CFI-1115A, firmware 13.60): `games --all` listed its 14 titles
> with their names, and `launch` started a PS5 homebrew title. The console closed PS5Term
> to do so. Starting a retail game was not tried,
> and neither was a list with a PS4 title in it.

## What you need

The same as [`run`](PS5_PROGRAMS.md): an ELF loader on port 9021. `ps5tool` is a PS5 program
and PS5Term cannot start one by itself.

## `games`

One line per installed title, sorted by title id: the id, its kind and its name.

| Kind | Meaning |
|---|---|
| `ps5` | A PS5 title |
| `ps4` | A PS4 title |
| `other` | Something else the console keeps a PS5-style entry for, such as its own apps |

The list is read from the console's own title folders (`/user/appmeta`, and for PS4 titles also
`/system_data/priv/appmeta`). Nothing is changed.

## `launch TITLEID`

Starts a PS5 title, as if you had picked it on the home screen. The console switches to it,
and it may close PS5Term to do so; open PS5Term again afterwards.

If the title does not start, `ps5tool` prints the console's error code and, when it knows
it, what the code means:

| Code | Meaning |
|---|---|
| `0x8002....` | The console's kernel refused to start it |
| `0x80940033` | The console starts no homebrew title right now |

## PS4 titles are refused

`launch` starts **PS5 titles only**. A PS4 package has switched a console off when it was
started this way on firmware 13.60, so `ps5tool` checks first and refuses:

```text
/data$ run /data/ps5term/bin/ps5tool.elf launch CUSA00001
ps5tool: not starting CUSA00001: it is a PS4 title, and starting one has switched a console off.
```

It also refuses the console's own apps (ids starting `NPXS`), an id that is not installed,
anything that is not a title id (four capital letters and five digits), and any launch while
nobody is signed in on the console. A title counts as PS4 if anything about it is: a `CUSA`
id, or a PS4-style details file beside its PS5 one. There is no option to turn the check off. Start PS4 titles
from the home screen.

## For developers

- Source: `tooling/ps5-tools/ps5tool.c`; the parts with no PS5 calls are in
  `tooling/ps5-tools/ps5tool_logic.h`.
- Build: `tools/build-ps5-tools.sh` (called by `tools/build.sh`) writes
  `build/ps5-tools/ps5tool.elf` and copies it to `assets/backend/ps5tool.elf`.
- Tests: `tests/ps5-tools/test_ps5tool.c`, run by `tools/test-terminal.sh`.
