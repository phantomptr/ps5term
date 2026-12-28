#!/usr/bin/env bash
# PS5Term - build the PS5 programs' startup code (third_party/sdk-crt) and print its path.
# Link with -nostartfiles and this file. SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
sdk="$root/.deps/backend/sdk-v0.50/ps5-payload-sdk"
source="$root/third_party/sdk-crt"
out="$root/build/sdk-crt"
mkdir -p "$out"
linker="$("$sdk/bin/prospero-llvm-config" --bindir)/ld.lld"
[[ -x $linker ]] || linker=$(command -v ld.lld || command -v ld.lld-18)
# The flags of the SDK's own crt/Makefile.
flags=(-ffreestanding -fno-builtin -nostdlib -fPIC -target x86_64-sie-ps5 -fno-plt
       -fno-stack-protector -fvisibility-nodllstorageclass=default -Wall -fms-extensions
       -Wno-microsoft-anon-tag -O1)
objects=()
for name in crt syscall klog nid kernel rtld rtld_so rtld_sprx rtld_payload rtld_dlfcn mdbg \
            patch kernel_procio kernel_iommu; do
    "$sdk/bin/clang" -c "${flags[@]}" -o "$out/$name.o" "$source/$name.c" >&2
    objects+=("$out/$name.o")
done
"$sdk/bin/clang" -c "${flags[@]}" -masm=intel -o "$out/_start.o" "$source/_start.S" >&2
"$linker" -m elf_x86_64 -r -o "$out/crt1.o" "${objects[@]}" "$out/_start.o"
printf '%s\n' "$out/crt1.o"
