# Feature access and readiness

New to PS5Term? Start with the [user guide](GUIDE.md).

Every action works with a keyboard alone, a mouse alone (through the on-screen
keyboard and buttons), a keyboard and mouse, or a controller alone. On-screen hints
name the keys of the input used last: keyboard, mouse or controller.

| Action | Keyboard | Mouse | Controller |
|---|---|---|---|
| Enter commands | Type, Enter | Keyboard button, click keys, Run | Triangle, D-pad/Cross, R2 |
| Esc, Tab, Ctrl, Alt, arrows, page keys | The keys themselves | Last two rows of the on-screen keyboard | Last two rows; Ctrl and Alt apply to the next key, Shift (R3) to terminal keys |
| Function keys, Del, Ins in programs | F1-F12 (with Shift/Ctrl/Alt), Delete, Insert, while a Linux program runs | On-screen F1-F10, Del, Ins | On-screen F1-F10, Del, Ins |
| Guide: first steps, controls, first commands, which Linux, connecting, problems | F1 in the built-in shell; arrows, Enter, Esc closes | Guide button; click a topic or a button, right-click closes | L3 → Guide; D-pad, Cross opens, Circle goes back |
| Settings | Ctrl+Shift+S; F6 in the built-in shell | Settings button | Options |
| Navigate Settings | Tab/Shift+Tab or Up/Down; Enter/Space | Click the control | D-pad Up/Down; Cross activates focused control |
| SSH on/off | Settings: focus Enable/disable SSH, Enter/Space | Toggle or Enable/disable SSH | Focus SSH, Cross |
| Show/hide password | F2 in Settings, or focus button | Show/hide password | Triangle in Settings |
| Change password | F3 in Settings, type, Enter, confirm | Change password, click keys, Next/Save | Square in Settings, on-screen keyboard |
| Cancel password edit | Esc | Cancel, or right-click | Circle |
| Mouse speed | Left/Right in Settings, or focus -/+ | -/+ buttons | D-pad Left/Right |
| Restart the SSH server | F5 in Settings, or focus Restart SSH | Restart SSH button | Focus Restart SSH, Cross |
| Start/stop Linux | Settings: focus Start/Stop Linux, Enter/Space | Start/Stop Linux button | Focus Start/Stop Linux, Cross |
| Choose /mnt/ps5: /data or / | Settings: focus Linux sees, Enter/Space | Linux sees button | Focus Linux sees, Cross |
| Linux environments (Alpine, Ubuntu): install, open, make default, remove | Settings: focus Alpine, Ubuntu and disk space, Enter; then Tab/arrows, Enter, Esc back | Alpine, Ubuntu and disk space button, then its buttons; right-click back | Focus Alpine, Ubuntu and disk space, Cross; D-pad, Cross, Circle back |
| Grow persistent storage to 1, 2 or 4 GiB | Linux environments: focus Grow to, Enter (Linux stopped) | Grow to button | Focus Grow to, Cross (Linux stopped) |
| Delete the Linux disk or its backup (frees PS5 space; do it before uninstalling) | Linux environments: focus Delete, Enter twice | Delete button, twice | Focus Delete, Cross twice |
| Run a PS5 program in the tab ([PS5_PROGRAMS.md](PS5_PROGRAMS.md)) | `run PATH [ARGS]` in the built-in shell; Ctrl+C stops it | Stop button | L2+Circle stops it |
| Tools: start Linux, the browser terminal, sharing, the title list and more without typing | Ctrl+Shift+P; Up/Down, Enter or 1-9, Esc closes | Tools button, or right-click → Tools; click a row, right-click closes | L3 → Tools; D-pad, Cross starts, Circle closes |
| Linux programs on the PS5's own CPU, experimental ([README](../tooling/native-linux/README.md)) | `lx --install` (Alpine; also `ubuntu`, `debian`, `fedora`), then `lx`, `lx COMMAND` or `lx --in NAME` in the built-in shell | As for `run` | As for `run` |
| Bash on the PS5's own CPU | `bash` in the built-in shell (needs `lx --install`; fetched on first use) | As for `run` | As for `run` |
| A terminal in a web browser | `web [PORT]`: shows the address and a password made for that start; Ctrl+C stops it | As for `run` | As for `run` |
| A folder as a network drive (WebDAV; tried with `curl` from a Mac) | `share [FOLDER]`: shows the address and a password made for that start; Ctrl+C stops it | As for `run` | As for `run` |
| Mosh (a connection that survives Wi-Fi drops) | `mosh [PORT]`: shows the command to type on your computer | As for `run` | As for `run` |
| Tailscale (sign the console in to your Tailscale network; reaching it that way is not tried yet) | `tailscale up` to sign in, `tailscale status`, any `tailscale` command, `tailscale stop` | As for `run` | As for `run` |
| List the Linux systems with their sizes; delete one (asks first) | `lx --list`, `lx --remove NAME` | Tools → Linux systems; as for `run` | Tools → Linux systems; as for `run` |
| Copy a Linux system to a file and back (needs Alpine installed) | `lx --export NAME FILE.tar.gz`, `lx --import NAME FILE.tar.gz`, then `lx --in NAME` | As for `run` | As for `run` |
| List every installed title; start a PS5 title ([PS5_TOOLS.md](PS5_TOOLS.md)) | `games --all`, `launch TITLEID` | As for `run` | As for `run` |
| Change shortcuts and controller buttons ([below](#keys-and-buttons)) | Settings: focus Keys and buttons, Enter; choose one, Enter, press the new keys; Esc cancels | Keys and buttons; click one, then press its new key or button | Focus Keys and buttons, Cross; choose one, Cross, press the new button; Circle cancels |
| Text size | Settings: focus Text, Enter | Text button | Focus Text, Cross |
| Language (Auto follows the PS5) | Settings: focus Language, Enter | Language button | Focus Language, Cross |
| Restart the shell | F5 in the built-in shell, or once Linux has stopped | Restart shell button; click twice to restart a running Linux | Cross when offline |
| Stop a command | Ctrl+C | Stop button | L2+Circle, or Ctrl then c |
| On-screen keyboard | Ctrl+Shift+K; F4 in the built-in shell | Keyboard button | Triangle |
| Select text | Ctrl+Shift+Space; arrows/PgUp/PgDn move, Space starts here, Enter copies, Esc cancels | Drag; double/triple-click; in programs that use the mouse, Select text from the menu, then drag | L3 → Select text; D-pad/L1/R1 move, Square starts here, Cross copies, Circle cancels |
| Copy/paste | Ctrl+Shift+C/V, Ctrl/Shift+Insert | Right-click menu; middle-click paste | L3 → Copy / Paste |
| Actions menu (Select all, Clear, tabs, split, find) | Shift+F10 or Menu key; arrows, Enter; what makes no sense now is not shown | Right-click (outside the output in programs that use the mouse) | L3, D-pad, Cross |
| New / Close tab | Ctrl+Shift+T / Ctrl+Shift+W | + after the tabs / x on the tab | L3 → New tab / Close tab |
| Split / unsplit | Ctrl+Shift+E | Split / Unsplit button | L3 → Split / unsplit |
| Focus other pane | Ctrl+Shift+O | Click its output, or right-click → Focus other pane | L3 → Focus other pane |
| Resize split panes | Ctrl+Shift+Left / Right | Drag the divider between panes | L3 → Divider left / Divider right |
| Switch tabs | Ctrl+Shift+1-4, or Ctrl+Page Up / Down (programs get these with one tab) | Click a tab | L3 → Previous tab / Next tab |
| Find text in retained output | Ctrl+Shift+F; type query; Enter/Down next, Up previous, F5 refresh, Esc close | Right-click → Find text; Previous/Next/Refresh/Close buttons | L3 → Find text; Triangle types; L1/R1 cycle; Circle closes |
| Saved commands: save the typed line (or copied text), use one, remove one | Ctrl+Shift+M; Up/Down, Enter uses, Delete removes (twice), 1-9 use that one, Esc closes | Right-click → Saved commands; click a row, Remove at its right, right-click closes | L3 → Saved commands; D-pad, Cross uses, Square removes (twice), Circle closes |
| QR code of the SSH address, for a phone | Shown in Settings while SSH is on | Shown in Settings | Shown in Settings |
| QR code of any text | `qr TEXT` in the built-in shell | On-screen keyboard | On-screen keyboard |
| Complete a command or file name (built-in shell) | Tab | Tab on the on-screen keyboard | Tab on the on-screen keyboard |
| Search earlier lines (built-in shell) | Ctrl+R, type, Ctrl+R older, Enter runs, Esc cancels | Ctrl then r on the on-screen keyboard | Ctrl then r on the on-screen keyboard; Circle cancels |
| Theme (app and terminal colours) | Settings: focus Theme, Enter | Theme button | Focus Theme, Cross |
| Scroll output | Page Up/Down in the built-in shell; Shift+Page Up/Down in Linux | Wheel; Shift+wheel for pages | D-pad |
| Mouse in programs | - | Programs that ask get the mouse; hold Shift, or use Select text, to select | - |
| Stop Linux, Grow storage, Remove an environment, Delete disk or backup (confirm) | Press again within 5 s | Click again | Cross again |
| Close Settings | Esc or focus Back, Enter | Back or right-click | Circle |
| About (credits, version, disclaimer) | F1 in Settings, or focus About PS5Term; Esc back | About PS5Term; Back or right-click | Focus About PS5Term, Cross; Circle back |

Tab and Shift+Tab are terminal input in Linux when no app dialog/menu is open. In the
built-in shell Tab completes: the first word to a command, any other word (or one with a
slash) to a file or folder name in the shell's directory; when several fit and nothing more
can be added, they are listed. Names with characters outside printable ASCII are not offered,
because the input line cannot hold them. Ctrl+R searches earlier lines: type part of one,
Ctrl+R again for an older match, Enter runs it, an arrow key keeps it to edit, Esc or Ctrl+G
goes back to what was being typed. With a controller, use Ctrl then r on the on-screen
keyboard; Circle cancels. The first tab's earlier lines (32) and the built-in shell's folder
are kept in `/data/ps5term/private` and come back at the next launch; Linux cannot read
that folder. Settings focus follows the screen top to bottom. App
menus own input while open; Esc returns to the terminal. Password entry does
not send typed secrets to the terminal or diagnostics. Clipboard is app-local.

SSH is the app-owned server with editable password and public-key commands. Log in
as `ps5term` for the built-in native shell and SFTP of the PS5's files, or as `linux`
for a real Linux shell with its own PTY. Up to four SSH connections run at once, each with up to four session channels. The built-in
shell is not a complete POSIX shell; use `help` to see its commands. Public-key
management is through SSH commands, not a Settings key editor.

The experimental Linux subsystem starts from Settings → Start Linux or from a `linux`
SSH login. Stop Linux returns to the native console, after flushing and remounting its
disks. `/mnt/data` persists; root-system changes are discarded. `/mnt/ps5` shows the PS5's
`/data` by default, or everything the app can see if `/` is chosen in Settings.
Outbound IPv4 works through the app, and nothing can connect in unless the owner opens a
port with `linux-port` in the built-in shell. See
[subsystem controls and limitations](SUBSYSTEM.md). Native jails and hardware
virtualization are research directions.

Controller, Remote Play and SSH paths were exercised on a phat console at firmware
13.60. Physical USB keyboard and mouse handling is covered by host regression tests
only; a host test is not proof of PS5 device behavior.

Text size cycles small, normal, medium and large and is saved between launches. A new
install starts with medium, which is easier to read on a TV. In controller
text selection, Square resets the anchor, L1/R1 page, and Circle cancels. Clipboard
contents stay inside PS5Term. See [Linux environments and packages](SUBSYSTEM.md#linux-environments-and-packages).

Find text performs a case-sensitive literal search within retained physical rows,
including UTF-8 pasted from the app clipboard. It does not join wrapped rows.
Results refresh when the query changes or Refresh is activated; continuous output
does not restart the search. Scanning is incremental, with at most 2048 matches
and a 96-byte query. A + after the count means additional matches were omitted.
The selected match is highlighted. Search owns input and preserves the shell draft.

Up to four tabs have separate screens, scrollback, drafts and shell sessions.
New tab uses the active tab's shell type: a native built-in shell, or an independent
Linux PTY in the existing guest. Linux tabs start in the default environment (Base
unless you choose another); Open on the Linux environments screen starts a new tab in
Alpine or Ubuntu, and `exit` there ends that tab's shell. The four guest-agent
PTY slots are shared with SSH; exhaustion is reported without closing another shell.
Inactive tabs continue processing bounded output. Closing a tab releases only its
shell. The primary tab cannot be closed and owns the shared Linux VM; Settings
start/stop actions return to it. Stopping Linux ends all its PTYs, including SSH.
Session tabs and commands are not restored after closing the app.

Split shows two sessions side by side, creating a second tab if needed. Each shell
receives its actual pane size. The highlighted pane owns typing, search and text
selection; clicking the other pane focuses it without sending the click to the
program. Wheel scrolling focuses the pane under the pointer. Selecting a hidden tab
replaces the focused pane. Unsplit keeps both sessions alive. Closing an extra tab
while split returns to its surviving neighbor at full width. The divider can be moved
by dragging it, with Ctrl+Shift+Left/Right, or from the L3 menu; when the screen is not
split, Ctrl+Shift+Left/Right go to the program as usual. Only two side-by-side panes
are supported.

The native shell includes `du [-shk] [path]` for one allocated-storage summary,
without starting Linux. It defaults to the current directory and KiB; `-h` formats
human-readable units. Hidden entries count; symlinks are not traversed, hard-linked
files count once, and sparse files use their allocated blocks. Scans yield between
small batches and Ctrl+C cancels them. 32 directory levels, 100000 visited entries and 2048
hard-link identities are fixed limits. A filesystem permission/metadata error or
limit failure reports an error and no complete summary; the native firmware may
restrict link metadata. Use the Linux `du` for its full options and multiple operands.

Native filename expansion supports `*` and `?` in the final component, for example
`ls /data/*.log`. Matches sort by byte value; spaces and shell operators in names
stay within one argument. Quotes and backslash escapes protect literal characters;
unquoted variable values can supply patterns. Dotfiles require a leading dot in
the pattern. Unmatched patterns stay literal. Matching is byte-oriented, so `?`
matches one byte, not a full Unicode character.

Wildcard directory components, bracket expressions and unquoted patterns in
redirection targets are rejected before a pipeline runs or opens its redirections.
Use Linux for full shell expansion. Native limits are 31 arguments per pipeline
stage, 32 KiB of expanded argument storage and 100000 directory entries per pipeline.
Scans process at most 32 work units per tick and can be interrupted.

System commands in the native shell:

- `ps [-f]` lists processes. The console shows an app only its own process, so on
  13.60 `ps` lists PS5Term and says so. Each listing checks the app's own record
  against its real pid, parent and user; if a different firmware changes the record
  layout, `ps` falls back to PID and name and says why.
- `kill [-SIG | -s SIG] PID...` and `kill -l`. Signal 0 checks a PID without sending
  anything. PID 1 and PS5Term itself are refused; close the app from the Home screen.
- `uptime`, `nproc`, and `sysinfo` (model, CPUs, firmware SDK version, kernel build,
  uptime, app pid/uid, and what the app may see).
- `free [-h]`. The PS5 kernel has no memory-total sysctls, so it prints PS5Term's own
  memory use and says console totals are not available.
- `sysctl [-n] NAME...` reads kernel values: text, numbers, or the first 64 bytes of
  a structure in hex. Setting values is not supported.

`df` is not available in the native shell because the app may not query filesystem
sizes; use `df` in Linux for its own disks.

## Keys and buttons

Settings → Keys and buttons changes 13 keyboard shortcuts and, for the terminal, seven
controller buttons (L1, R1, R2, L3, R3, Square, Triangle).

- A shortcut is two of Ctrl, Shift and Alt with a letter, digit, sign or Space, or a function
  key. A function key you choose no longer reaches programs in Linux.
- A key or button that is taken swaps with the one you are changing, so nothing is left
  without one. **Restore defaults** puts all of them back.
- Always the same: Options (Settings), Cross, Circle, L2, the D-pad, Ctrl+Shift+1-4 (tabs), and
  every button in lists, Settings, search and text selection.
- They are kept in `/data/ps5term/keys`, one a line, only those that differ:

  ```text
  key tools Ctrl+Alt+B
  button run Triangle
  ```

  `key` takes tools, saved-commands, menu, settings, keyboard, find, select, copy, paste,
  new-tab, close-tab, split, other-pane; `button` takes menu, keyboard, run, delete,
  earlier-line, later-line, shift. Lines that make no sense are skipped. Delete the file to
  start again.
