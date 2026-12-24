#!/usr/bin/env python3
"""make_files.py BOARD FOLDER: an eMMC file with version 7, a release with
version 8, and what the eMMC has to hold after the update. For a test on
another system than the one that runs test_update.py.

SPDX-License-Identifier: GPL-2.0-only
"""
import hashlib
import os
import sys

import layouts as L

b, out = L.BOARDS[sys.argv[1]], sys.argv[2]
os.makedirs(out)
old, new = L.emmc(b, '7'), L.make(b, '8')
want = bytearray(old)
idb = L.idblock(b, '8')
for lba in (64, 1088):
    want[lba * L.SEC:lba * L.SEC + len(idb)] = idb
end = max(b.fit * L.SEC + ((b.total + 511) & ~511) + o + s for _, o, s in b.images)
end = min((end + L.SEC - 1) // L.SEC, b.nv[0])
want[b.fit * L.SEC:end * L.SEC] = new[b.fit * L.SEC:end * L.SEC]
for name, data in (('emmc', old), ('new.img', new), ('emmc.want', want)):
    with open(os.path.join(out, name), 'wb') as f:
        f.write(data)
with open(os.path.join(out, 'SHA256SUMS.txt'), 'w', newline='\n') as f:
    f.write('%s  new.img\n' % hashlib.sha256(new).hexdigest())
