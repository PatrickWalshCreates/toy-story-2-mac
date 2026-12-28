# SPDX-License-Identifier: GPL-3.0-or-later
"""Reads files out of a CD image: plain 2048-byte sectors (.iso, .cdr) or raw 2352-byte ones (.bin).

macOS's bsdtar finds nothing on the first game's disc, which carries its volume header twice.
"""
import struct


class NotADisc(Exception):
    pass


class Disc:
    def __init__(self, path):
        self.f = open(path, 'rb')
        head = self.f.read(16)
        self.size, self.skip = 2048, 0
        if head[:12] == b'\0' + b'\xff' * 10 + b'\0':
            self.size, self.skip = 2352, 24 if head[15] == 2 else 16
        self.files = {}                         # 'setup/hot98/stunt.exe' -> (first sector, bytes)
        root = None
        for n in range(16, 32):
            d = self.sector(n)
            if d[1:6] != b'CD001' or d[0] == 255:
                break
            if d[0] == 1 and root is None:
                root, self.wide = d[156:190], False
            elif d[0] == 2 and d[88:91] in (b'%/@', b'%/C', b'%/E'):
                root, self.wide = d[156:190], True
                break
        if root is None:
            raise NotADisc
        self.walk(root, '', 0)

    def sector(self, n):
        self.f.seek(n * self.size + self.skip)
        return self.f.read(2048)

    def pieces(self, start, size):
        if self.size == 2048:                   # in one go
            self.f.seek(start * 2048)
            while size > 0:
                b = self.f.read(min(size, 1 << 20))
                if not b:
                    raise EOFError
                yield b
                size -= len(b)
        while size > 0:
            b = self.sector(start)[:size]
            if len(b) < min(size, 2048):
                raise EOFError
            yield b
            start, size = start + 1, size - len(b)

    def walk(self, record, folder, depth):
        start, size = struct.unpack_from('<I4xI', record, 2)
        if depth > 8 or size > 1 << 20:
            raise NotADisc
        b, at = b''.join(self.pieces(start, size)), 0
        while at < len(b):
            n = b[at]
            if n < 34:                          # records do not cross sectors
                at = (at // 2048 + 1) * 2048
                continue
            r = b[at:at + n]
            at += n
            name = r[33:33 + r[32]]
            if name in (b'\0', b'\1'):
                continue
            name = name.decode('utf-16-be' if self.wide else 'latin-1', 'replace').split(';')[0].rstrip('.').lower()
            if r[25] & 2:
                self.walk(r, folder + name + '/', depth + 1)
            else:
                self.files[folder + name] = struct.unpack_from('<I4xI', r, 2)

    def read(self, name):
        return b''.join(self.pieces(*self.files[name]))

    def copy(self, name, target):
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open('wb') as out:
            for b in self.pieces(*self.files[name]):
                out.write(b)
