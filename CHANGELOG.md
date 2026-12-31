# What's new in PS5Term

## 00.001.013 (2026-12-31)

- **A thank-you to everyone who supports us.** Settings > About PS5Term > Thank you shows a heart
  of stars, one for each person, and their names.

## 00.001.012 (2026-12-29)

- **`run`, `lx`, `games` and `launch` work on firmware 14.42 without a trick.** With some loaders
  they still ended with "the launcher did not start", because PS5Term's own folder was closed to
  the launcher. A user found this on a real PS5 and tested the same change by hand. Thank you!
- **`chmod` takes letters too**, such as `chmod u+x file` or `chmod go-w file`.

## 00.001.011 (2026-12-28)

- **`run`, `lx`, `games` and `launch` can start on firmware 14.23, 14.40 and 14.42.** Until now
  they always ended with "the launcher did not start" there. Not tested on a PS5 with one of these
  versions yet: if it still happens to you, please tell us.
- **The end of a long output is no longer lost** when a program prints a lot and the app is slow.
- **Ctrl+C gives you the tab back** when something keeps printing after its program has ended.

## 00.001.010 (2026-12-27)

- **SSH no longer gets stuck full.** Four computers that fell asleep or lost their network while
  connected kept everyone else out until you pressed Restart SSH. Now they make room.
- **Accented, Cyrillic and Greek letters are sharp** on buttons and headings, and in every text
  size.
- **Settings tells you when a choice cannot be saved**, for example because the drive is full.
- **`games --all` lists PS4 games too.** Installed PS4 games were missing from the list.

## 00.001.009 (2026-12-24)

- **SSH works again after rest mode** by itself. Before, it stayed silent until you pressed
  Restart SSH.
- **Leaving the built-in Linux is clear now:** type `poweroff` and you are back in the PS5's
  shell. Before, Settings still said that Linux was running. The Guide named the wrong command.
- **Middle-click pastes what you just selected** with the mouse.
- Messages name the button you see: Restart shell.

## 00.001.008 (2026-12-23)

- **A Guide for new users.** It opens the first time and asks what you would like to do: look at
  the PS5's files, use Linux, connect from a computer, or learn the controls. Later it is at the
  top of the screen. It also explains which Linux to choose and what to do when something goes
  wrong.
- **A new look.** Real buttons with icons, larger text, the controller's own symbols in the
  hints, a tidier menu, and folders and errors in colour.
- **Much smoother.** Drawing takes about a fifth of the time it did. A screen with text used to
  drop to 30 frames a second; now it stays at 60.
- **Easier to read on a TV:** a new medium text size, used for new installs. Others can choose it
  in Settings → Text.
- Plainer words throughout, in all 21 languages.

## 00.001.007 (2026-12-23)

- **Your own keys and buttons.** Settings → Keys and buttons: choose an action, then press the
  new key or controller button. If it is already used, the two swap. The hints on screen show
  your choices.
- **Tidier Settings.** The password's buttons are next to the password, and language, theme,
  text size, mouse speed and keys are together in one place.
- **Easier to read in Chinese, Japanese and Korean:** the menus were drawn in the thinnest style
  of the font; now they use the normal one.

## 00.001.006 (2026-12-23)

- **Linux at full speed (experimental).** `lx --install` fetches Alpine Linux and `lx` opens it
  on the PS5's own CPU, with no emulator: about 40 times faster than the built-in Linux in a
  simple test. Ubuntu, Debian and Fedora too (`lx --install ubuntu`). It needs an ELF loader on
  port 9021, like `run`.
- **New on top of it:** `web` (this console's shell in a browser), `share` (a folder as a
  network drive), `mosh`, `tailscale` and `bash`.
- **Tools menu.** Start all of that without typing: L3 → Tools on a controller, Ctrl+Shift+P on
  a keyboard, or the Tools button.
- **Titles:** `games --all` lists everything installed and `launch TITLEID` starts a PS5 title.
- **Less typing:** Tab completes commands and file names, Ctrl+R searches earlier lines, and
  saved commands keep the ones you use often. `help` is now one short page with topics.
- **Five themes, a QR code** for your phone's SSH app, and Chinese, Japanese and Korean text in
  the terminal.
- **Servers in the built-in Linux** can be opened to your network: `linux-port add 8080`.
- **Firmware 14.xx:** a fix for `run` and everything that uses it, by ZigZagBoi1. We only have
  a 13.60 console, so please tell us how it goes.

`web` and `share` are not encrypted: use them on your own network and stop them with Ctrl+C.

## 00.001.005 (2026-11-13)

- Free the space before uninstalling: Settings → Linux environments and storage now has
  **Delete Linux disk...** and **Delete backup**. The PS5 keeps PS5Term's data folder after an
  uninstall, and the Linux disk in it can be several GiB (issue #1).
- Removing an environment is safer: it can no longer touch PS5 files if that environment is
  opened while the removal runs.
- Growing the Linux disk now fails cleanly when the PS5 is short of space, and keeps your
  last good backup if an earlier growth did not finish.
- Fixes: a Linux session slot lost each time Linux stopped while the environments screen was
  refreshing; an install cut short no longer blocks the next one; `run` gives large programs
  time to load, can be cancelled with Ctrl+C while starting, and passes empty arguments.

## 00.001.004 (2026-11-08)

- New Linux environments screen (Settings → Linux environments): install and open Alpine
  or Ubuntu 24.04 LTS, each in its own tab, with `apk` or `apt` packages kept on the
  Linux disk. Make one the default for new Linux tabs, or remove it.
- Grow the Linux disk to 1, 2 or 4 GiB (Ubuntu wants 1 GiB). Growing again now works too.
- New `run` command in the built-in shell: run a PS5 program (ELF) in the tab, ncurses
  menus included, through your ELF loader on port 9021. Ctrl+C interrupts it.
- When you `exit` a Linux tab, it says the shell ended instead of "Linux stopped".
- Full-screen programs no longer show a grey background where they ask for black.

## 00.001.003 (2026-11-08)

- PS5Term now speaks all 21 languages of its website. New: Chinese (Simplified and
  Traditional), Japanese, Korean, Vietnamese, Arabic, Persian, Hindi, Bengali and Thai.
- It follows the PS5's language; choose another in Settings → Language. Linux and its programs
  stay as a normal Linux would be.

## 00.001.002 (2026-11-08)

- PS5Term speaks your language: German, Spanish, French, Italian, Polish, Portuguese
  (Brazil), Russian, Turkish, Hungarian and Indonesian. It follows the console's language;
  choose another in Settings → Language.
- Accented and Cyrillic letters now show in every text size.

## 00.001.001 (2026-11-08)

- Start Linux and Stop Linux in Settings now take you straight to the shell.
- About (Settings → About PS5Term, or F1 in Settings) shows the version, credits and the
  new website, [ps5term.phantomptr.com](https://ps5term.phantomptr.com/).

## 00.001.000 (2026-11-08)

First release.

- A terminal on the PS5's screen that works with a controller, a keyboard, or a
  keyboard and mouse. Tabs, split panes, search and copy/paste.
- A built-in shell for the PS5's own files, with system commands such as `ps`,
  `sysinfo` and `sysctl`. Type `help`.
- An SSH and SFTP server you can turn on in Settings. Log in as `ps5term` for the
  built-in shell, or as `linux` for a real Linux shell. Change the password in
  Settings, or add your own key.
- Optional Linux inside the app, with Alpine and `apk`, internet access, and your PS5
  files at `/mnt/ps5`. It runs interpreted, so it suits shell work rather than heavy
  computing.

Tested on a launch PS5 (CFI-1115A) on firmware 13.60 only.
