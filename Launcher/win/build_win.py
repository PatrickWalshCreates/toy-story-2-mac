# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the game on the player's PC from their own disc image. build_game.py does this on a Mac, and has what both share.

  build_win.py <launcher folder> <disc image> <build folder> <Game folder> <picture.bmp>

<launcher folder> holds kit/ (the recompiler, its runtime and the compiler) and port/ (this project's code). The output is
build_game.py's: "P <percent> <text>", "E <text>", "G <id>" and "T <id>". The finished folder replaces <Game folder> only at
the very end, so a failed build never harms a working one.
"""
import importlib.util, json, os, shutil, struct, sys, zlib
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.dont_write_bytecode = True
sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[1])]
from build_game import Problem, open_disc, run, say, unpack     # noqa: E402

QUIET = {'creationflags': 0x08000000 | 0x4000} if os.name == 'nt' else {}   # no console window, below normal priority


def load_kit(kit):
    """win/install.py of the kit has the compiler's and the linker's command lines."""
    spec = importlib.util.spec_from_file_location('kit_install', kit / 'win/install.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def make_icon(bmp, file):
    """A square piece of the title picture (as Art.swift's Cutout), with round corners"""
    start, (size, width, height, _, bits) = struct.unpack_from('<I', bmp, 10)[0], struct.unpack_from('<IiiHH', bmp, 14)
    left, top, side = 121, 90, 140
    if bits != 24 or size != 40 or width < left + side or height < top + side:
        raise ValueError('another title picture')
    stride = (width * 3 + 3) & ~3

    def pixel(x, y):
        at = start + (height - 1 - top - y) * stride + (left + x) * 3
        return bmp[at + 2], bmp[at + 1], bmp[at]

    def chunk(name, data):
        return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))
    pictures = []
    for n in (16, 20, 24, 32, 40, 48, 64, 128, 256):
        rows, r, step = bytearray(), n * 0.2, side / n
        for y in range(n):
            rows.append(0)
            for x in range(n):
                if step > 1:                    # smaller: the average of the pixels under this one
                    box = [pixel(i, j) for j in range(int(y * step), max(int(y * step) + 1, int((y + 1) * step)))
                           for i in range(int(x * step), max(int(x * step) + 1, int((x + 1) * step)))]
                    color = [sum(c) // len(box) for c in zip(*box)]
                else:                           # larger: between the four around it
                    u, v = (min(max((k + .5) * step - .5, 0), side - 1.001) for k in (x, y))
                    i, j, fu, fv = int(u), int(v), u % 1, v % 1
                    color = [int((a * (1 - fu) + b * fu) * (1 - fv) + (c * (1 - fu) + d * fu) * fv)
                             for a, b, c, d in zip(pixel(i, j), pixel(i + 1, j), pixel(i, j + 1), pixel(i + 1, j + 1))]
                dx, dy = (max(r - k - .5, k + .5 - n + r, 0) for k in (x, y))
                rows += bytes(color) + bytes([int(255 * min(max(r + .5 - (dx * dx + dy * dy) ** .5, 0), 1))])
        pictures.append((n, b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', n, n, 8, 6, 0, 0, 0))
                         + chunk(b'IDAT', zlib.compress(bytes(rows), 9)) + chunk(b'IEND', b'')))
    head, at = struct.pack('<HHH', 0, 1, len(pictures)), 6 + 16 * len(pictures)
    for n, data in pictures:
        head += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(data), at)
        at += len(data)
    file.write_bytes(head + b''.join(data for _, data in pictures))


def main(resources, image, build, app, picture):
    kit, port = resources / 'kit', resources / 'port'
    sys.path.insert(0, str(port / 'tools'))
    manifest = json.loads((port / 'discs.json').read_text(encoding='utf-8'))
    game = manifest['game']
    disc = open_disc(image, game)
    id_, title = game['id'], game['title']
    print('G', id_, flush=True)
    build.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(build.parent).free < 2000 * 1000 * 1000:
        raise Problem('Building needs 2 GB of free disk space.')
    if build.exists():
        shutil.rmtree(build)
    gen, objects, new = build / 'gen', build / 'objects', build / 'Game'
    for folder in (gen, objects, new / 'game'):
        folder.mkdir(parents=True)
    unpack(disc, game, new / 'game')
    art = disc.read(game['picture'])
    picture.parent.mkdir(parents=True, exist_ok=True)
    picture.write_bytes(art)
    print('T', id_, flush=True)
    icon = build / 'game.ico'
    try:
        make_icon(art, icon)
    except (ValueError, IndexError, struct.error) as error:
        print('icon:', error, flush=True)

    tools = load_kit(kit)
    say(16, 'Translating the game for 64-bit Windows')
    shutil.copytree(kit / 'recomp', build / 'recomp')
    for f in (port / 'recomp').glob('*.py'):
        shutil.copy(f, build / 'recomp')
    print(run([sys.executable, '-X', 'utf8', kit / 'win/run.py', build / 'recomp/x86lift.py', new / 'game' / game['exe'], gen / 'rec.c',
               '--hooks', port / 'games' / id_ / 'hooks.txt'], 'Translating the game failed.', **QUIET), flush=True)

    # -march: SSE4.1 and the like, which every PC that runs Windows 11 has, and nearly every one with Windows 10.
    flags = ['-march=x86-64-v2', '-fwrapv', '-fno-strict-aliasing', '-include', str(kit / 'runtime/compat/win_compat.h'),
             '-D__USE_MINGW_ANSI_STDIO=1', '-D_FILE_OFFSET_BITS=64', '-D_CRT_RAND_S']
    for folder in (kit / 'runtime/compat/include', gen, kit / 'runtime', kit / 'runtime/x86', kit / 'runtime/glide', kit / 'overlay', port / 'runtime'):
        flags += ['-I', str(folder)]
    ours = [kit / 'runtime/win32/main.c', *(port / 'games' / id_).glob('*.c'), *(port / 'runtime').glob('*.c')]
    sources = sorted([(f, '-O1') for f in gen.glob('*.c')] + [(f, '-O2') for f in ours], key=lambda s: -s[0].stat().st_size)

    def compile_(source):
        file, level = source
        try:
            tools.compile_c(str(file), str(objects / (file.stem + '.obj')), level, flags)
        except RuntimeError as error:
            raise Problem(f'Compiling {file.name} failed.') from error
    say(30, 'Compiling the game')
    with ThreadPoolExecutor(tools.jobs()) as pool:
        tasks = [pool.submit(compile_, s) for s in sources]
        try:
            for i, task in enumerate(as_completed(tasks), 1):
                task.result()
                say(30 + 60 * i // len(tasks), 'Compiling the game')
        except BaseException:
            pool.shutdown(cancel_futures=True)
            raise

    say(91, 'Putting the game together')
    tools.resources(str(objects / 'app.res'), str(icon))
    made = [str(objects / (f.stem + '.obj')) for f, _ in sources]
    spare = [o for o in made if os.path.basename(o).startswith('hook_')]       # stand-ins for what game.c defines
    try:
        tools.link(str(new / (title + '.exe')), [o for o in made if o not in spare] + [str(objects / 'app.res')],
                   [str(kit / 'lib' / n) for n in ('libpc_runtime.a', 'libSDL3.dll.a')], True, str(objects), spare)
    except RuntimeError as error:
        raise Problem('Linking the game failed.') from error
    shutil.copy(kit / 'bin/SDL3.dll', new)
    shutil.copytree(kit / 'licenses', new / 'licenses')
    (new / 'build.txt').write_text(manifest['build'] + '\n')
    say(98, 'Putting the game in place')
    old = build / 'Old'
    try:
        if app.exists():
            app.rename(old)
        try:
            new.rename(app)
        except OSError:
            if old.exists():
                old.rename(app)
            raise
    except PermissionError as error:
        print(error, flush=True)
        raise Problem('Windows won’t replace the game while one of its files is open. Quit the game, then try again.')
    shutil.rmtree(build, ignore_errors=True)
    say(100, 'Ready to play')


if __name__ == '__main__':
    try:
        main(*(Path(a).absolute() for a in sys.argv[1:6]))
    except Problem as problem:
        print('E', problem, flush=True)
        sys.exit(1)
    except Exception as error:
        import traceback
        traceback.print_exc(file=sys.stdout)
        print('E The build stopped unexpectedly:', error, flush=True)
        sys.exit(1)
