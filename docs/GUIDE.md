# PS5Term user guide

The same guide is in the app: it opens the first time you start PS5Term, and later from
**Guide** at the top of the screen, L3 → Guide, or F1.

## Start here

1. Install PS5Term ([how](../README.md#install)) and open it.
2. The Guide asks what you would like to do. Choose **Look at the PS5's files** to run your
   first command, or **Start typing** to go straight to the terminal.
3. Type a command on the line at the bottom and press Enter (R2 on the controller).

No keyboard? Press Triangle for the one on the screen: the D-pad chooses a key, Cross types it.

## Controls

| To do this | Controller | Keyboard |
|---|---|---|
| Open or close the on-screen keyboard | Triangle | F4 |
| Run what you typed | R2 | Enter |
| Delete a character | Square | Backspace |
| Bring back an earlier line | L1 | Up |
| Stop the running command | L2 + Circle | Ctrl+C |
| Scroll | D-pad, with the keyboard closed | Page Up / Page Down |
| Actions: tools, copy, paste, tabs, find | L3 | Shift+F10 |
| Settings | Options | F6 |
| Guide | L3 → Guide | F1 |

With a mouse, click any button, drag to select, right-click for the menu and middle-click to
paste. While a Linux program runs, the F-keys belong to it: use Ctrl+Shift+S for Settings and
Ctrl+Shift+K for the keyboard. Most of these can be changed in Settings → Keys and buttons.
The complete list is in [FEATURES.md](FEATURES.md).

## First commands

| Type | What it does |
|---|---|
| `ls` | Shows the files in this folder |
| `cd /data/homebrew` | Goes to another folder |
| `cat FILE` | Shows what is in a text file |
| `cp FILE COPY` | Copies a file; `mv` moves it, `rm` deletes it |
| `games` | Lists your homebrew and games |
| `sysinfo` | Facts about your PS5 |
| `clear` | Empties the screen |
| `help` | Every command, by topic |

Tab finishes a name for you. Careful with `rm`: what it deletes is gone.

You can do a lot without typing: **Tools** at the top starts Linux, opens a terminal in your
computer's browser, shares a folder and more.

## Which Linux?

PS5Term has two, and you can use both.

| | Linux on the PS5's processor | Built-in Linux |
|---|---|---|
| Speed | Fast: runs at full speed | Slower: good for a quick job |
| Needs | An ELF loader on port 9021 | Nothing else |
| Systems | Alpine, Ubuntu, Debian, Fedora | Its own small system; Alpine and Ubuntu can be added |
| Open it | Tools → Linux, or type `lx --install` once, then `lx` | Settings → Start Linux |
| From your computer | Only inside PS5Term | Over SSH, as `linux` |
| Your files | Kept in the installed system | Keep them in `/mnt/data` |

Start with the first one if you use an ELF loader. If not, take the second. To
leave, type `exit` in the fast one and `poweroff` in the built-in one. More: [the fast one](../tooling/native-linux/README.md),
[the built-in one](SUBSYSTEM.md).

## Connect from a computer or phone

1. Turn on SSH in Settings.
2. On the computer, open a terminal and type the command Settings shows, for example
   `ssh -p 2222 linux@192.168.1.50`.
3. Enter the password from Settings. **Show password** reveals it.
4. On a phone, scan the code in Settings with an SSH app.

For files, use any SFTP program with the same address and password, port 2222, user `ps5term`.

Anyone with the password can use your console: only turn SSH on in a network you trust.

## If something goes wrong

| What you see | What to do |
|---|---|
| A command does not stop | Press L2 and Circle together, or Ctrl+C |
| It says the ELF loader is missing | Start your ELF loader (port 9021) and try again. The built-in Linux works without it |
| The text is too small | Settings → Text: choose medium or large |
| The shell does not answer | Press **Restart shell** at the top |
| Your computer cannot connect | Check that SSH is on in Settings and that both are on the same network |

More questions: [the FAQ](https://ps5term.phantomptr.com/faq/).

Still stuck? Type `report` and send what it shows, with your question, to
[Discord](https://discord.gg/fzK3xddtrM) or a
[GitHub issue](https://github.com/phantomptr/ps5term/issues).
