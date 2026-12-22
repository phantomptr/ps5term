#!/usr/bin/env bash
# PS5Term - put the guest's own scripts (tooling/subsystem/guest/overlay/usr/bin) into the
# shipped Linux root image without a full Buildroot build. SPDX-License-Identifier: GPL-3.0-or-later
#
#   bash tools/update-guest-overlay.sh          (Linux, with e2fsprogs: debugfs, e2fsck)
#
# Only those script files change: each is replaced in place with mode 0755, owner root and a
# fixed date, the filesystem is checked, and the image's SHA-256 is updated in
# assets/linux/guest.json and tooling/subsystem/guest-images.json. A full rebuild
# (tools/build-modern-guest.sh) produces the same files from the same overlay.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
image="$root/assets/linux/root-riscv64.bin"
overlay="$root/tooling/subsystem/guest/overlay/usr/bin"
stamp=20261022154000
for tool in debugfs e2fsck sha256sum python3; do
    command -v "$tool" >/dev/null || { echo "missing required command: $tool" >&2; exit 2; }
done
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$image" "$work/root.bin"
commands="$work/commands"
: >"$commands"
for file in "$overlay"/*; do
    name=$(basename "$file")
    [[ $name =~ ^[a-z0-9-]+$ ]] || { echo "unexpected overlay file: $name" >&2; exit 2; }
    if debugfs -R "cat /usr/bin/$name" "$work/root.bin" 2>/dev/null | cmp -s - "$file"; then
        continue
    fi
    echo "updating /usr/bin/$name"
    {
        echo "rm /usr/bin/$name"
        echo "write $file /usr/bin/$name"
        echo "set_inode_field /usr/bin/$name mode 0100755"
        echo "set_inode_field /usr/bin/$name uid 0"
        echo "set_inode_field /usr/bin/$name gid 0"
        for field in atime ctime mtime; do
            echo "set_inode_field /usr/bin/$name $field $stamp"
        done
    } >>"$commands"
done
if [[ ! -s $commands ]]; then
    echo "The image already holds the overlay's scripts."
    exit 0
fi
debugfs -w -f "$commands" "$work/root.bin" >/dev/null 2>"$work/debugfs.log" ||
    { cat "$work/debugfs.log" >&2; exit 1; }
e2fsck -fn "$work/root.bin" >/dev/null || { echo "the updated image fails e2fsck" >&2; exit 1; }
for file in "$overlay"/*; do
    debugfs -R "cat /usr/bin/$(basename "$file")" "$work/root.bin" 2>/dev/null | cmp -s - "$file" ||
        { echo "readback differs: $(basename "$file")" >&2; exit 1; }
done
[[ $(stat -c %s "$work/root.bin") == $(stat -c %s "$image") ]] || { echo "size changed" >&2; exit 1; }
cp "$work/root.bin" "$image"
digest=$(sha256sum "$image" | cut -d' ' -f1)
python3 - "$root" "$digest" <<'PY'
import json, sys
from pathlib import Path
root, digest = Path(sys.argv[1]), sys.argv[2]
for path in (root / 'assets/linux/guest.json', root / 'tooling/subsystem/guest-images.json'):
    data = json.loads(path.read_text())
    data['images']['root-riscv64.bin']['sha256'] = digest
    path.write_text(json.dumps(data, indent=2) + '\n')
PY
echo "root-riscv64.bin $digest"
