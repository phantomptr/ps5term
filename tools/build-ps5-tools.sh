#!/usr/bin/env bash
# PS5Term - build ps5tool (tooling/ps5-tools), the PS5 program that lists installed titles
# and starts one, with the pinned PS5 payload SDK, in the Linux build container.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk="$root/.deps/backend/sdk-v0.50/ps5-payload-sdk"
[[ -x "$sdk/bin/prospero-clang" ]] || bash "$root/tools/build-run-payload.sh" >/dev/null # fetches the SDK
out="$root/build/ps5-tools"
mkdir -p "$out"
export PS5_PAYLOAD_SDK="$sdk"
# The two Sony libraries hold the foreground user and the title launcher.
"$sdk/bin/prospero-clang" -O1 -Wall -Wextra -Werror -o "$out/ps5tool.elf" \
    "$root/tooling/ps5-tools/ps5tool.c" -lSceUserService -lSceSystemService
# The app hands this out to /data like lxrun; it is built from source and never committed.
mkdir -p "$root/assets/backend"
cp "$out/ps5tool.elf" "$root/assets/backend/ps5tool.elf"
sha256sum "$out/ps5tool.elf"
