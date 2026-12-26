# Security Policy

## Supported versions

Only the **latest release** receives fixes. Please reproduce an issue on the newest
[release](https://github.com/phantomptr/ps5term/releases) before reporting.

## Report a security problem

**Please don't open a public issue for it.** Report it privately instead:

1. Open **[Report a security problem](https://github.com/phantomptr/ps5term/security/advisories/new)** and sign in to GitHub.
2. Give it a short title and say what someone could do with it.
3. Add the steps that show it, your PS5Term version (Settings → About PS5Term) and your PS5
   firmware. Leave out your SSH password.
4. Press **Submit report**. Only you and the maintainer can see it.

**No GitHub account?** Say on the [UndefinedLab Discord](https://discord.gg/fzK3xddtrM) only
*that* you found a security problem, without any details. The maintainer will contact you
privately.

**What happens next.** The maintainer checks it and answers in the same private report. A
confirmed problem is fixed in a new release first; details are published only after that, with
credit to you if you like. PS5Term is made by a volunteer in their free time, so there is no
promised date, but security reports go first.

### Private or a normal issue?

| What you found | Where |
| --- | --- |
| Someone can log in, run commands or read files without the password or a key | Private report |
| A program inside Linux can reach the PS5 beyond the shared folder | Private report |
| Someone on the network can crash the app | Private report |
| The app crashes or a command fails while you use it | [Normal issue](https://github.com/phantomptr/ps5term/issues/new/choose) |
| You forgot the SSH password or can't connect | [Normal issue](https://github.com/phantomptr/ps5term/issues/new/choose) or Discord |
| Not sure | Private report |

## Scope

PS5Term runs on a jailbroken PS5 and trusts the local network it is on.

- **SSH and SFTP (port 2222, off by default).** Logins use the password shown in
  Settings or keys in `/data/ps5term/ssh/authorized_keys`. A way to log in, run commands
  or reach files without those, to escape the per-connection limits, or to crash the app
  from the network is in scope.
- **The Linux guest.** It can reach the internet through the app's NAT, but nothing can
  connect in to it unless you open a port (`linux-port add`). A way for a program inside Linux to reach the PS5 beyond the shared
  folder chosen in Settings (`/mnt/ps5`) is in scope.
- **Out of scope:** anything that needs the SSH password or physical access to the
  console, the choice to share `/` with Linux (Settings warns about it), and issues in
  the jailbreak, loader or other payloads.
