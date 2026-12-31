# PS5Term

<p align="center">
  <a href="https://ps5term.phantomptr.com/"><img src="site/assets/og.jpg" alt="PS5Term: a real terminal, on your PS5" width="100%" /></a>
</p>

<h3 align="center">A real terminal on your PS5: its files, Linux, and SSH from your computer.</h3>

<p align="center">
  Free and open source, for a jailbroken PS5. With a controller, a keyboard or a mouse. In 21 languages.
</p>

<p align="center">
  <a href="https://github.com/phantomptr/ps5term/releases/latest"><img alt="Download" height="36" src="https://img.shields.io/badge/⬇_Download-0f9b84?style=for-the-badge&logo=github&logoColor=white" /></a>
  <a href="https://ps5term.phantomptr.com/"><img alt="Website" height="36" src="https://img.shields.io/badge/Website-ff5c7a?style=for-the-badge&logo=safari&logoColor=white" /></a>
  <a href="https://discord.gg/fzK3xddtrM"><img alt="Discord" height="36" src="https://img.shields.io/badge/Discord-5865F2?style=for-the-badge&logo=discord&logoColor=white" /></a>
  <a href="https://ps5term.phantomptr.com/faq/"><img alt="Help" height="36" src="https://img.shields.io/badge/Help-8a7dff?style=for-the-badge&logo=readthedocs&logoColor=white" /></a>
  <a href="docs/GUIDE.md"><img alt="User guide" height="36" src="https://img.shields.io/badge/User_guide-f59e0b?style=for-the-badge&logo=gnometerminal&logoColor=white" /></a>
</p>

<p align="center">
  <a href="https://github.com/phantomptr/ps5term/releases"><img alt="release" src="https://img.shields.io/github/v/release/phantomptr/ps5term?display_name=tag&sort=semver&color=blue" /></a>
  <a href="https://github.com/phantomptr/ps5term/releases"><img alt="downloads" src="https://img.shields.io/github/downloads/phantomptr/ps5term/total?color=blue" /></a>
  <a href="https://github.com/phantomptr/ps5term/stargazers"><img alt="stars" src="https://img.shields.io/github/stars/phantomptr/ps5term?color=f5b301" /></a>
  <a href="LICENSE"><img alt="license" src="https://img.shields.io/badge/license-GPL--3-green" /></a>
  <img alt="firmware" src="https://img.shields.io/badge/PS5_firmware-13.60_tested-brightgreen" />
</p>

## What it does

<table>
  <tr>
    <td width="50%" valign="top">
      <img src="site/assets/shots/linux.webp" alt="The Guide's page about the two kinds of Linux" width="100%" />
      <h4>🐧 Real Linux</h4>
      Alpine, Ubuntu, Debian or Fedora at full speed (experimental), or a small built-in Linux that needs nothing else.
    </td>
    <td width="50%" valign="top">
      <img src="site/assets/shots/settings.webp" alt="Settings, with SSH at the top" width="100%" />
      <h4>💻 From your computer</h4>
      Turn on SSH, and type commands or copy files from a computer or phone.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src="site/assets/shots/tools.webp" alt="The Tools menu with nine tools" width="100%" />
      <h4>🧰 Tools without typing</h4>
      A terminal in your browser, a folder as a network drive, your installed titles: pick it from a menu.
    </td>
    <td width="50%" valign="top">
      <img src="site/assets/shots/keys.webp" alt="Keys and buttons: every key and button that can be changed" width="100%" />
      <h4>🎮 Any input alone</h4>
      Everything works with a controller, a keyboard or a mouse. Change the keys and buttons as you like.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src="site/assets/shots/htop.webp" alt="htop in the built-in Linux" width="100%" />
      <h4>📊 The programs you know</h4>
      curl, nano, tmux and htop are there from the start, with tabs, split panes, search and copy and paste.
    </td>
    <td width="50%" valign="top">
      <img src="site/assets/shots/guide.webp" alt="The Guide: what would you like to do?" width="100%" />
      <h4>👋 A guide for beginners</h4>
      New to a terminal? The Guide shows you your first commands and helps when something goes wrong.
    </td>
  </tr>
</table>

<details>
<summary><b>Everything it does, in detail</b></summary>
<br />

- **Your PS5's files**, with the usual commands: `ls`, `cat`, `cp`, `mv`, `grep`, `sha256sum`,
  pipes and redirects. Tab finishes a name, Ctrl+R finds an earlier line.
- **Linux at full speed** (experimental): `lx` runs Alpine, Ubuntu, Debian or Fedora on the
  PS5's own processor, with their packages. It needs an ELF loader on port 9021 and has been
  tried on one console only. [More](tooling/native-linux/README.md)
- **A built-in Linux** that needs nothing else, with `curl`, `nano`, `tmux` and `htop`. It is
  emulated, so slower. [More](docs/SUBSYSTEM.md)
- **SSH and SFTP** on port 2222, with a password or your own key, and a QR code for your phone:

  ```sh
  ssh -p 2222 linux@<PS5-IP>                # A real Linux shell; starts Linux if needed.
  command ssh -T -p 2222 ps5term@<PS5-IP>   # The PS5's own files and commands.
  sftp -P 2222 ps5term@<PS5-IP>             # Copy files.
  ```

- **Tools without typing**: Linux, a terminal in any browser (`web`), a folder as a network
  drive (`share`), `mosh`, `tailscale`, and the list of installed titles.
- **PS5 programs in a tab**: `run /data/homebrew/bin/tool` starts a PS5 ELF program,
  [full-screen ones included](docs/PS5_PROGRAMS.md); `launch TITLEID` starts a
  [PS5 title](docs/PS5_TOOLS.md).
- **Tabs, split panes, search, copy and paste, saved commands**, five themes and four text sizes.
- **Any input, alone.** Every action works with a keyboard, a mouse or a controller, and you can
  change the keys and buttons.
- **21 languages**, following your PS5's.

Everything it can do, and how with each input: [FEATURES.md](docs/FEATURES.md).
`share` was tried with `curl`, not yet with Finder or Windows; signing in to `tailscale` is not
tried yet.

</details>

## Start in three steps

1. **Install it:** open [ProsperoStore](https://prosperostore.net/) on your jailbroken PS5 and find **PS5Term** under Utilities. Or do it [by hand](#install).
2. **Open it.** The first time, a Guide asks what you would like to do.
3. **Type `ls`** on the line at the bottom and press Enter. With a controller, Triangle opens the keyboard and R2 runs the line.

Want to connect from your computer? Turn on SSH in **Settings**: it shows the command and the
password. The [user guide](docs/GUIDE.md) explains the rest, the [FAQ](https://ps5term.phantomptr.com/faq/) answers single
questions, and [CHANGELOG.md](CHANGELOG.md) says what is new.

## Install

**From ProsperoStore (easiest):** open [ProsperoStore](https://prosperostore.net/) on the PS5,
find **PS5Term** under Utilities and install it. New versions show up there as updates.

**By hand:** download `PS5Term-<version>.zip` from the
[Releases page](https://github.com/phantomptr/ps5term/releases), copy the complete
`FAKE99260` folder to `/data/homebrew/FAKE99260` on the console (for example with
[PS5Upload](https://ps5upload.phantomptr.com/)), and launch it with your homebrew launcher.

Either way a compatible jailbreak and native app loader are required. The app owns its
SSH/SFTP server and needs no separately sent payload; only `run`, `lx` and what builds on them
need an ELF loader on port 9021. Updating keeps your
settings, SSH password and Linux files (they live in `/data/ps5term`).

**Uninstalling:** the PS5 keeps `/data/ps5term` when the app is removed, and the Linux disk
there can be several GiB. Before uninstalling, open Settings → Alpine, Ubuntu and disk space,
stop Linux and choose **Delete Linux disk...** (and **Delete backup** if shown). Already
uninstalled? Install PS5Term again, delete the disk the same way, then uninstall. What is left
afterwards is a few small files (settings and SSH keys).

## What it doesn't do

- The built-in shell is not a full POSIX shell: no other programs, job control or
  scripts. Use the `linux` login or Start Linux for that.
- The built-in Linux is emulated, so it suits small jobs rather than heavy work. Its
  outbound IPv4 network goes through the app, and nothing can connect in to it unless you
  open a port (`linux-port add 8080` in the built-in shell).
  Changes outside `/mnt/data` are lost when it stops.
- The terminal draws Latin, Greek, Cyrillic, box drawing, and Chinese, Japanese and Korean
  text. Arabic, Hebrew, Thai, Indic scripts and emoji show a replacement mark there (the
  app's own screens are translated into every language above).
- We can only test on firmware 13.60 and a phat console (CFI-1115A). A user confirmed `lx`,
  `games`, SSH and the built-in Linux on 14.42 (CFI-1216A). Reports from other firmware are
  welcome.

## Controls

The hints at the bottom of the screen always show the keys of what you used last. The first
ones to know:

| | Controller | Keyboard |
|---|---|---|
| On-screen keyboard | Triangle | F4 |
| Run | R2 | Enter |
| Stop a command | L2 + Circle | Ctrl+C |
| Actions menu | L3 | Shift+F10 |
| Settings | Options | F6 |
| Guide | L3 → Guide | F1 |

While a Linux program runs, F-keys belong to it; Ctrl+Shift+S opens Settings and Ctrl+Shift+K the
keyboard. Every control is in [FEATURES.md](docs/FEATURES.md), and most can be changed in
Settings → Keys and buttons.

## Build and test

```sh
make release
```

Build on Linux. Output: `dist/FAKE99260/` and `dist/PS5Term-<version>.zip`. The
release build, its definitions and the checks to run first are in
[releasing](docs/RELEASE.md); see also [testing](docs/TESTING.md) and
[getting started](docs/GETTING_STARTED.md).

The renderer uses bundled antialiased JetBrains Mono at native 1920x1080, at 12, 16, 20 and
24 px (172 columns and 29 rows at 16 px). It includes accented Latin, Greek, Cyrillic,
arrows and Powerline symbols; box and block characters are drawn to fill their cells.
Regenerate the atlas with Pillow 12.0.0 and `tools/generate-font-atlas.py`. No console
font dependency is required. The optional Bash 5.3.20 SDK link audit and Linux shell
smoke suite are documented in [BASH_PORT.md](docs/BASH_PORT.md); Bash is not an
installed native session backend. Development boundaries and retired legacy components
are in [development scope](docs/DEVELOPMENT_SCOPE.md).

## Disclaimer

> **PS5Term is provided for research, educational, interoperability, and homebrew
> development purposes only.** It is not affiliated with, endorsed by, or connected to
> Sony Interactive Entertainment Inc. "PlayStation" and "PS5" are trademarks of Sony
> Interactive Entertainment Inc., used here for identification only.
>
> **Use this software entirely at your own risk.** It is provided "as is", without
> warranty of any kind, express or implied, including but not limited to warranties of
> merchantability, fitness for a particular purpose, and non-infringement.

**➡ Full terms: [DISCLAIMER.md](DISCLAIMER.md).** By downloading, building, installing,
or using this software you accept them in full. If you do not agree, do not use it.

- **It runs commands on a modified PS5** with the app's permissions. A mistaken command
  can delete or corrupt data the app can reach. Back up anything you cannot afford to
  lose before you begin.
- **SSH opens port 2222 on your network.** Anyone who can reach it with the password or
  an authorised key can run commands and transfer files. Keep it on a network you
  trust, and switch it off when you don't need it.
- **No piracy.** It must not be used to copy, distribute, or run software you do not
  lawfully own or are licensed to use.
- **No support is guaranteed.** This is a free, volunteer-built tool.

## Credits

PS5Term builds on other people's work. Each entry says how: **included** (their source
is in this repository or built into the app), **derived** (their code adapted into
PS5Term), **library** (a dependency the build pulls in), **fetched on request**
(downloaded from its own home when you use the feature; not shipped with PS5Term), or
**reference** (read to learn how something works; no code taken). Full notices are in
[NOTICE.md](NOTICE.md).

**Included:**
* [libvterm](https://www.leonerd.org.uk/code/libvterm/) (Paul Evans): the terminal
  emulation, in [`third_party/libvterm`](third_party/libvterm)
* [wolfSSH](https://github.com/wolfSSL/wolfssh) and [wolfSSL](https://github.com/wolfSSL/wolfssl)
  (wolfSSL Inc.): the SSH and SFTP server and its cryptography, built from verified
  source archives with PS5Term's patches
* [TinyEMU](https://bellard.org/tinyemu/) (Fabrice Bellard): the RISC-V machine that
  runs Linux, in [`third_party/tinyemu`](third_party/tinyemu)
* [libslirp](https://gitlab.freedesktop.org/slirp/libslirp) (the QEMU project and
  contributors): the Linux guest's network, in [`third_party/libslirp`](third_party/libslirp)
* The Linux guest, built with [Buildroot](https://buildroot.org/):
  [Linux](https://kernel.org/), [OpenSBI](https://github.com/riscv-software-src/opensbi),
  [musl](https://musl.libc.org/), [BusyBox](https://busybox.net/),
  [ncurses](https://invisible-island.net/ncurses/), curl, Mbed TLS, nano, tmux, htop,
  jq, less, tree and e2fsprogs
* [JetBrains Mono](https://www.jetbrains.com/lp/mono/) (JetBrains): the terminal font,
  in [`third_party/jetbrains-mono`](third_party/jetbrains-mono)
* [Noto Sans](https://github.com/notofonts) SC, TC, JP, KR, Arabic, Devanagari, Bengali and
  Thai (Adobe, Google and the Noto Project Authors, SIL Open Font License): the app's
  translated text in those scripts, rendered ahead of time into `assets/i18n` by
  `tools/generate-i18n.py`; licenses in [`third_party/noto`](third_party/noto)
* [font8x8](https://github.com/dhepper/font8x8) (Daniel Hepper): the public-domain
  bitmap font, in [`third_party/font8x8`](third_party/font8x8)
* The icon, selection artwork and the music track "Night Drive" by BlackBearReloaded

**Derived:**
* ps5-native-app-boilerplate (BlackBearReloaded):
  the native app foundation
* [shsrv](https://github.com/ps5-payload-dev/shsrv) (John Törnblom): the local command
  backend, in [`third_party/shsrv`](third_party/shsrv)
* [ps5sshd](https://github.com/intestinate/ps5sshd) (intestinate): the legacy SSH
  service, in [`third_party/ps5sshd`](third_party/ps5sshd)

**Libraries:**
* [PS5 Payload SDK](https://github.com/ps5-payload-dev/sdk) (John Törnblom), with its
  LLVM libc++ headers, and [zlib](https://zlib.net/)
* [GoogleTest](https://github.com/google/googletest) for host tests only

**Fetched on request:**
* [Alpine Linux](https://www.alpinelinux.org/) minirootfs and the `apk` packages you
  install
* [Ubuntu Base](https://cdimage.ubuntu.com/ubuntu-base/) 24.04 and the `apt` packages you
  install
* Optional packaging tools: [UFS2Tool](https://github.com/SvenGDK/UFS2Tool) (SvenGDK),
  [MkPFS](https://github.com/PSBrew/MkPFS) (PSBrew) and
  [PacBrew](https://github.com/ps5-payload-dev/pacbrew-repo) ports
* [GNU Bash](https://www.gnu.org/software/bash/) for the optional, uninstalled Bash port

**References:**
* [kstuff-lite](https://github.com/EchoStretch/kstuff-lite) (EchoStretch and the kstuff
  contributors): the native-executable capability record for one research profile
* [kodi-ps5](https://github.com/Phoenixx1202/kodi-ps5) (Phoenixx1202 and contributors):
  the native directory buffer requirement
* SharpProspero: the PS5 ELF format, while writing PS5Term's own converter
* [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain): the public
  libkernel mapping declarations

PS5Term is one tool among many. The PS5 scene is full of great work: loaders, kernel
patches, payloads, file managers and more. If something here saves you time, the people
behind those tools deserve the same thanks. Please support them too.

## License

PS5Term is free software under the GNU General Public License v3.0 or later; see
[LICENSE](LICENSE). Included third-party code keeps its own license, next to the code or
in the app's `licenses` folders; see [Credits](#credits) and [NOTICE.md](NOTICE.md).
Corresponding source for the Linux guest is described in [SUBSYSTEM.md](docs/SUBSYSTEM.md).

## Author

Created and maintained by **PhantomPtr** ([phantomptr.com](https://phantomptr.com/)).
PS5Term's website: [ps5term.phantomptr.com](https://ps5term.phantomptr.com/).

* [Follow me on X (@phantomptr)](https://x.com/phantomptr)
* Also by PhantomPtr: [PS5Upload](https://github.com/phantomptr/ps5upload), which sends
  games, apps and homebrew to a jailbroken PS5 (and can install PS5Term).

## Found a security problem?

Please don't open a public issue. [Report it privately](https://github.com/phantomptr/ps5term/security/advisories/new):
only you and the maintainer can see it. [SECURITY.md](SECURITY.md) has the steps, also
without a GitHub account.

## Support

If you find this tool useful, consider buying me a coffee!

* Discord server, UndefinedLab: [https://discord.gg/fzK3xddtrM](https://discord.gg/fzK3xddtrM)
* Support me on Ko-fi: [https://ko-fi.com/B0B81S0WUA](https://ko-fi.com/B0B81S0WUA)

[![Support me on Ko-fi](https://storage.ko-fi.com/cdn/kofi3.png?v=3)](https://ko-fi.com/B0B81S0WUA)

**Crypto**, straight to my hardware wallet. Send each coin only on its own network;
anything else can't be recovered.

| Coin | Network | Address |
| --- | --- | --- |
| BTC | Bitcoin | `bc1q36gxkvd3wfxy9azm8hft3rru9m6m9hjvn7u20n` |
| ETH | Ethereum | `0x2e787654db543B69FB011E16995C274dFAfc2286` |
| SOL | Solana | `G1q5XCCn3mePYpcx7uY17CwDsUaAZTcty56huUDvVqjG` |
| XRP | XRP Ledger | `rEVq3si3sm9NuWNuZiUZFKsUtwC3w9SrjR` (no destination tag needed) |

QR codes for each are on [the PS5Upload website](https://ps5upload.phantomptr.com/#thanks).

### Thank you

A gift supports every PhantomPtr project, not just one app. That's why each of them thanks the
same people:

<!-- supporters -->
Sponge Bob · Niftyas · BigPapii420 · clincher · Heng · Ice · Marv530e · mikekay1 · San · aazzawe · TheOnlyDRAGooN (z3rounit) · Dennis · gabuscus · Slappula · ALi · Andre · b1ackcoffee · Bud · DM · drsam · f0d · GorFMan · Jakob Trammell · Jasx316 · JB · Joe Szymkowicz · John Malpas · Jojo007 · Khairul Hazziq Zufar Che Zulkifly · kheops · LEO · Lucky · maephisto · MagneTo · Matt · Moes · Peejay571 · PS5FOREVA · Ronnie K. · RunWhiteboyRun · Thanks man · The One Piece Is Real · USER · Mohd Rahimi Samsuddin · KreeD · Moleculdoooo · nebula · SailorJill · Waleed · Ayan Bhattacharya · B3aver08 · Beetle · David Rabilero · Doobey · Florian · Gr33k420 · hernanr1993 · J. R. Acosta · Joey Lam · kuttenkop de kutjelikker · mais · Mehmet · Niko · Pablo · Ry · Saketh · StrijderNL · thanks · TOPMUSICMAN8 · Ferko · GerardoPTC · Christian · Meylan · Milan Jana · Dan · Muucuusss · Tom · AciDFliX · Angry Cj · Bakasur · giorgen71 · Griffdaddy · here · K3n1ch1V · Kornakkel · Marc · Mayankk! · Pedro Madureira · peter · reo · Rubén · Snowcone Wizard · Turcan Vadim · Zeiko · Luc56 · cybercho · thdork · broski · Reinyaa · Man Nguyen · TheSpielor · WordsWorthLess · LSSwart · washbear · Kojo220 · OLEKSII MARTYNOV · YouTube: Clawh

...and 13 people who gave without a name.
<!-- /supporters -->
