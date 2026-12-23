#!/usr/bin/env python3
"""ETSI's TETRA speech codec (EN 300 395-2 V1.3.1, the files attached to it), downloaded from ETSI into tetra/codec/
for a build of one's own:

  python3 tools/tetra/fetch_codec.py
  make -C src TETRA_CODEC=../tetra/codec

The code is ETSI's, all rights reserved: it is not part of OpenDMR, the folder is ignored by git, and a firmware built
with it is not to be passed on. Whether your use of it is allowed is for you to check with ETSI's terms.
"""
import hashlib
import io
import os
import sys
import urllib.request
import zipfile

URL = ('https://www.etsi.org/deliver/etsi_en/300300_300399/30039502/01.03.01_60/'
       'en_30039502v010301p0.zip')
SHA256 = '1fe18c4773c8ccb52ef23ca5b4a0b0841b38d54ddd5d9c7d86eb8b060f132f39'


def main():
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tetra', 'codec')
    request = urllib.request.Request(URL, headers={'User-Agent': 'fetch_codec/1'})
    with urllib.request.urlopen(request, timeout=60) as reply:
        data = reply.read()
    if hashlib.sha256(data).hexdigest() != SHA256:
        sys.exit('%s is not the file this was written for' % URL)
    os.makedirs(out, exist_ok=True)
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        names = [n for n in archive.namelist() if n.startswith('C-CODE/') and not n.endswith('/')]
        for name in names:  # their names in capitals, their #include in small letters
            with open(os.path.join(out, os.path.basename(name).lower()), 'wb') as f:
                f.write(archive.read(name))
    print('%d files in %s' % (len(names), os.path.normpath(out)))


if __name__ == '__main__':
    main()
