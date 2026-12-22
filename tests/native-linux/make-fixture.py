#!/usr/bin/env python3
"""PS5Term - make unpack_fixture.inc: a small gzip'd tar with a folder, a file, a symbolic
link, a hard link and a name longer than a tar header holds. SPDX-License-Identifier: GPL-3.0-or-later"""
import gzip, hashlib, io, tarfile
from pathlib import Path

buf = io.BytesIO()
with tarfile.open(fileobj=buf, mode='w', format=tarfile.GNU_FORMAT) as t:
    def add(name, data=None, typ=None, link=None, mode=0o644):
        i = tarfile.TarInfo(name); i.mode = mode; i.mtime = 0
        if typ: i.type = typ
        if link: i.linkname = link
        if data is not None:
            i.size = len(data); t.addfile(i, io.BytesIO(data))
        else:
            t.addfile(i)
    add('./', typ=tarfile.DIRTYPE, mode=0o755)
    add('./bin', typ=tarfile.DIRTYPE, mode=0o755)
    add('./bin/tool', b'#!/bin/sh\necho tool\n', mode=0o755)
    add('./bin/sh', typ=tarfile.SYMTYPE, link='/bin/tool')
    add('./bin/copy', typ=tarfile.LNKTYPE, link='bin/tool')
    add('./' + 'd' * 60 + '/' + 'f' * 70 + '.txt', b'long name\n')
    add('./text', b'The quick brown fox jumps over the lazy dog. ' * 40)
tar = buf.getvalue()
gz = gzip.compress(tar, 9, mtime=0)
stored = gzip.compress(b'stored block', 0, mtime=0)

def array(name, data):
    lines = [', '.join(str(x) for x in data[i:i + 24]) for i in range(0, len(data), 24)]
    return 'static const unsigned char %s[] = {\n    %s};\n' % (name, ',\n    '.join(lines))

Path(__file__).with_name('unpack_fixture.inc').write_text(
    '/* PS5Term - test data for unpack.h, made by tests/native-linux/make-fixture.py. SPDX-License-Identifier: GPL-3.0-or-later */\n'
    + array('fixture_gz', gz) + array('fixture_stored_gz', stored)
    + '#define FIXTURE_TAR_SIZE %d\n#define FIXTURE_GZ_SHA256 "%s"\n' % (len(tar), hashlib.sha256(gz).hexdigest()))
