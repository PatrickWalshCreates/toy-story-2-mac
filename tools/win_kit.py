# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the kit for Windows PCs in work/win/kit from an installed "Need for Speed Classics" 0.2.1 for Windows (GPL-3.0-or-later,
source: https://github.com/PatrickWalshCreates/nfs-classics-pc-recompile/tree/58d56f277bd14bec99f9396045bed627d64021ed):

  win_kit.py <the folder kit in its program folder> work/win/kit

Its runtime library is changed in two places, each a name of the same length:
- runtime/host/host.cpp, MakeDirs: the player's folder is %LOCALAPPDATA%\\Toy Story 2 Buzz Lightyear
- runtime/x86/x86_rt.c, x86_fatal: calls launch_error_box (runtime/start.c here) for compat_error_box
"""
import shutil
import sys
from pathlib import Path

PARTS = ('bin', 'cc', 'lib', 'licenses', 'overlay', 'python', 'recomp', 'runtime', 'COPYING', 'NOTICE', 'SOURCE.txt',
         'THIRD_PARTY_NOTICES.md', 'VERSION', 'win/app.manifest', 'win/install.py', 'win/run.py', 'mac/game_variant.py')
CHANGES = (('host.cpp.obj', b'/Need for Speed Classics PC\0', b'/Toy Story 2 Buzz Lightyear\0'),
           ('x86_rt.c.obj', b'\0compat_error_box\0', b'\0launch_error_box\0'))


def members(data):
    """An ar archive: name, start and end of each file in it"""
    assert data[:8] == b'!<arch>\n'
    at, names = 8, b''
    while at < len(data):
        head = data[at:at + 60]
        size, name = int(head[48:58]), head[:16].rstrip()
        start = at + 60
        if name == b'//':
            names = data[start:start + size]
        elif name[:1] == b'/' and name[1:].isdigit():
            name = names[int(name[1:]):].split(b'\n')[0].split(b'\0')[0]
        yield name.rstrip(b'/').decode(), start, start + size
        at = start + size + size % 2


def main(source, target):
    if '58d56f277bd14bec99f9396045bed627d64021ed' not in (source / 'SOURCE.txt').read_text():
        sys.exit('This needs the kit of Need for Speed Classics 0.2.1 for Windows.')
    if target.exists():
        sys.exit(f'{target} is there already.')
    for part in PARTS:
        a, b = source / part, target / part
        b.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(a, b, ignore=shutil.ignore_patterns('__pycache__')) if a.is_dir() else shutil.copy(a, b)
    library = target / 'lib/libpc_runtime.a'
    data = bytearray(library.read_bytes())
    for name, old, new in CHANGES:
        (start, end), = [(s, e) for n, s, e in members(data) if n.replace('\\', '/').split('/')[-1] == name]
        assert len(old) == len(new) and data[start:end].count(old) == 1, name
        at = data.index(old, start, end)
        data[at:at + len(old)] = new
    library.write_bytes(data)
    print('the kit is in', target)


if __name__ == '__main__':
    main(Path(sys.argv[1]), Path(sys.argv[2]))
