#!/usr/bin/env python3
# PS5Term - stop the build when a PS5 program does not know a firmware it should start on.
# SPDX-License-Identifier: GPL-3.0-or-later
"""The startup code compares the console's version with a list. A version that is missing there
ends the program before main(), without a word (reported on 14.42, issue #4)."""
from pathlib import Path
import struct
import sys

VERSIONS = (0x13600000, 0x14000000, 0x14100000, 0x14200000, 0x14220000, 0x14230000, 0x14400000,
            0x14420000)


def missing(data):
    return [version for version in VERSIONS if struct.pack('<I', version) not in data]


def main(paths):
    failed = False
    for path in map(Path, paths):
        for version in missing(path.read_bytes()):
            print(f'{path.name} does not know firmware {version >> 24:x}.{version >> 16 & 255:02x}',
                  file=sys.stderr)
            failed = True
    return 1 if failed or not paths else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
