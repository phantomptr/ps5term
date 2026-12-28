#!/usr/bin/env bash
# PS5Term - build lxrun (tooling/native-linux), the experimental runner for static x86-64
# Linux programs, with the pinned PS5 payload SDK, in the Linux build container.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk="$root/.deps/backend/sdk-v0.50/ps5-payload-sdk"
[[ -x "$sdk/bin/prospero-clang" ]] || bash "$root/tools/build-run-payload.sh" >/dev/null # fetches the SDK
out="$root/build/native-linux"
mkdir -p "$out"
export PS5_PAYLOAD_SDK="$sdk"
crt=$(bash "$root/tools/build-sdk-crt.sh") # knows newer firmware than the SDK's own
# No stack protector: the trap handler runs before the runner's own thread pointer is back.
"$sdk/bin/prospero-clang" -O1 -Wall -fno-stack-protector -nostartfiles -Wno-unused-command-line-argument -o "$out/lxrun.elf" \
    "$root/tooling/native-linux/lxrun.c" "$crt"
# The smallest test input: a Linux program with no library.
"${HOST_CC:-clang-18}" --target=x86_64-linux-gnu -nostdlib -static -fuse-ld=lld -Wl,--build-id=none \
    -o "$out/hello" "$root/tooling/native-linux/hello.S"
"${HOST_CC:-clang-18}" --target=x86_64-linux-gnu -nostdlib -static -fuse-ld=lld -Wl,--build-id=none \
    -o "$out/vectors" "$root/tooling/native-linux/vectors.S"
"${HOST_CC:-clang-18}" --target=x86_64-linux-gnu -nostdlib -static -fuse-ld=lld -Wl,--build-id=none \
    -o "$out/spin" "$root/tooling/native-linux/spin.S"
# The app hands this out to /data for its `lx` command; like the run launcher, it is built
# from source and never committed.
mkdir -p "$root/assets/backend"
cp "$out/lxrun.elf" "$root/assets/backend/lxrun.elf"
sha256sum "$out/lxrun.elf" "$out/hello" "$out/vectors"
