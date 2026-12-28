# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the game on the player's Mac from their own disc image.

  build_game.py <resources> <disc image> <build folder> <folder for the game> [toy2]

<resources> holds kit/ (the recompiler and its runtime) and port/ (this project's code). Progress goes to stdout as
lines "P <percent> <text>", a failure as "E <text>", "G <id>" once the disc is known and "T <id>" once its title picture
is in <folder>/<id>.bmp. The finished app replaces an older one only at the very end, so a failed build never harms a
working one.
"""
import hashlib, json, os, plistlib, shutil, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path


class Problem(Exception):
    """Something the player can act on; shown as it is."""


def say(percent, text):
    print('P', percent, text, flush=True)


def run(args, what, **options):
    p = subprocess.run([str(a) for a in args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **options)
    if p.returncode:
        print(p.stdout.decode(errors='replace')[-4000:], flush=True)
        raise Problem(what)
    return p.stdout.decode(errors='replace')


def open_disc(path, game):
    from iso9660 import Disc, NotADisc
    try:
        disc = Disc(path)
    except (NotADisc, EOFError, struct.error, IndexError, UnicodeError):
        raise Problem('This isn’t a CD image this launcher can read, or the file is damaged.')
    if game['mark'] not in disc.files:
        raise Problem('This isn’t a disc of the PC game Toy Story 2: Buzz Lightyear to the Rescue.')
    return disc


def unpack(disc, game, target):
    """The files the original installer would have left, each checked."""
    say(2, 'Reading the disc image')
    wrong, missing = [], []
    try:
        total, done = sum(f[2] for f in game['files']), 0
        for name, to, size, digest in game['files']:
            if name not in disc.files:
                missing.append(name)
                continue
            out, h = target / to, hashlib.sha256()
            out.parent.mkdir(parents=True, exist_ok=True)
            with out.open('wb') as f:
                for piece in disc.pieces(*disc.files[name]):
                    f.write(piece)
                    h.update(piece)
            if h.hexdigest() != digest:
                wrong.append(name)
            done += size
            say(2 + 10 * done // total, 'Reading the disc image')
    except (EOFError, KeyError, ValueError):
        raise Problem('This disc image is incomplete or damaged. Try making it again.')
    if wrong or missing:
        print('unexpected files:', wrong, 'missing files:', missing, flush=True)
        if game['files'][0][0] in wrong:
            raise Problem('This is a different release of ' + game['title'] + '. Only the original English PC disc from 1999 is supported.')
        raise Problem('%d of the game’s files are damaged or missing in this disc image. Try making it again.' % len(wrong + missing))


def make_icon(resources, build, game, picture):
    """From the title picture; the launcher's own icon if that fails."""
    folder, large = build / 'AppIcon.iconset', build / 'icon.png'
    folder.mkdir()
    try:
        run([resources.parent / 'MacOS/BuzzToTheRescue', '--game-icon', game, picture, large], 'No icon.', timeout=30)
        for n in (16, 32, 128, 256, 512):
            run(['sips', '-z', n, n, large, '--out', folder / f'icon_{n}x{n}.png'], 'No icon.')
            run(['sips', '-z', 2 * n, 2 * n, large, '--out', folder / f'icon_{n}x{n}@2x.png'], 'No icon.')
        run(['iconutil', '-c', 'icns', folder, '-o', build / 'AppIcon.icns'], 'No icon.')
        return build / 'AppIcon.icns'
    except (Problem, OSError, subprocess.TimeoutExpired) as error:
        print('icon:', error, flush=True)
        return resources / 'AppIcon.icns'


def main(resources, image, build, games, only=None):
    kit, port = resources / 'kit', resources / 'port'
    sys.path.insert(0, str(port / 'tools'))
    manifest = json.loads((port / 'discs.json').read_text())
    game = manifest['game']
    disc = open_disc(image, game)
    id_, title = game['id'], game['title']
    print('G', id_, flush=True)
    build.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(build.parent).free < 2000 * 1000 * 1000:
        raise Problem('Building needs 2 GB of free disk space.')
    if build.exists():
        shutil.rmtree(build)
    gen, objects, new = build / 'gen', build / 'objects', build / 'Game.app'
    contents = new / 'Contents'
    files = contents / 'Resources/game'
    for folder in (gen, objects, files, contents / 'MacOS', contents / 'Frameworks'):
        folder.mkdir(parents=True)
    # Work from a plain copy: a downloaded app may run from a read-only place, and Python could not
    # load the decoder library from there without a second Gatekeeper question.
    shutil.copytree(kit / 'recomp', build / 'recomp')
    for f in (port / 'recomp').glob('*.py'):
        shutil.copy(f, build / 'recomp')
    unpack(disc, game, files)
    games.mkdir(parents=True, exist_ok=True)
    picture = games / (id_ + '.bmp')
    picture.write_bytes(disc.read(game['picture']))
    print('T', id_, flush=True)

    jobs = max(2, int(subprocess.run(['sysctl', '-n', 'hw.perflevel0.physicalcpu'], capture_output=True).stdout or 4))
    sdk = run(['xcrun', '--show-sdk-path'], 'Apple’s Command Line Tools are not working.').strip()
    say(16, 'Translating the game for Apple Silicon')
    lift = ['/usr/bin/python3', '-E', '-s', '-B', build / 'recomp/x86lift.py']
    print(run(lift + [files / game['exe'], gen / 'rec.c', '--hooks', port / 'games' / id_ / 'hooks.txt'],
              'Translating the game failed.'), flush=True)

    clang = ['xcrun', 'clang', '-isysroot', sdk, '-arch', 'arm64', '-mmacosx-version-min=15.0', '-std=gnu11', '-w', '-fwrapv',
             '-fno-strict-aliasing', '-DNDEBUG', '-I', gen, '-I', kit / 'runtime', '-I', kit / 'runtime/x86',
             '-I', kit / 'runtime/glide', '-I', kit / 'overlay', '-I', port / 'runtime']
    ours = [kit / 'runtime/win32/main.c', *(port / 'games' / id_).glob('*.c'), *(port / 'runtime').glob('*.c')]
    sources = sorted([(f, '-O1') for f in gen.glob('*.c')] + [(f, '-O2') for f in ours],
                     key=lambda s: -s[0].stat().st_size)

    def compile_(source):
        file, level = source
        run(clang + [level, '-c', file, '-o', objects / (file.stem + '.o')], 'Compiling ' + file.name + ' failed.')
    say(30, 'Compiling the game')
    with ThreadPoolExecutor(jobs) as pool:
        tasks = [pool.submit(compile_, s) for s in sources]
        for i, task in enumerate(as_completed(tasks), 1):
            task.result()
            say(30 + 60 * i // len(tasks), 'Compiling the game')

    say(91, 'Putting the game together')
    libraries = sorted((kit / 'Frameworks').glob('*.dylib'))
    sdl = [l for l in libraries if 'SDL3' in l.name]
    run(['xcrun', 'clang++', '-isysroot', sdk, '-arch', 'arm64', '-mmacosx-version-min=15.0', *sorted(objects.glob('*.o')),
         kit / 'lib/libpc_runtime.a', *sdl, '-Wl,-rpath,@executable_path/../Frameworks', '-lobjc', '-framework', 'Foundation',
         '-framework', 'AudioToolbox', '-framework', 'CoreFoundation',
         '-o', contents / 'MacOS' / id_], 'Linking the game failed.')
    for library in libraries:
        shutil.copy(library, contents / 'Frameworks')
    (contents / 'Info.plist').write_bytes(plistlib.dumps({
        'CFBundleExecutable': id_, 'CFBundleName': title, 'CFBundleIdentifier': 'toystory2mac.' + id_,
        'CFBundlePackageType': 'APPL', 'CFBundleShortVersionString': '1.0', 'CFBundleVersion': '1', 'CFBundleIconFile': 'AppIcon',
        'LSMinimumSystemVersion': '15.0', 'NSHighResolutionCapable': True, 'LSApplicationCategoryType': 'public.app-category.action-games'}))
    shutil.copy(make_icon(resources, build, id_, picture), contents / 'Resources/AppIcon.icns')
    shutil.copytree(kit / 'licenses', contents / 'Resources/licenses')
    (contents / 'Resources/build.txt').write_text(manifest['build'] + '\n')
    run(['chmod', '-R', 'u+w', new], 'Preparing the app failed.')
    say(96, 'Signing the app')
    for item in [*(contents / 'Frameworks').glob('*.dylib'), new]:
        run(['codesign', '--force', '--sign', '-', item], 'Signing the app failed.')
    app, old = games / (title + '.app'), build / 'Old.app'
    if app.exists():
        app.rename(old)
    try:
        new.rename(app)
    except OSError:
        if old.exists():
            old.rename(app)
        raise
    shutil.rmtree(build, ignore_errors=True)
    say(100, 'Ready to play')


if __name__ == '__main__':
    try:
        main(*(Path(a).resolve() for a in sys.argv[1:5]), *sys.argv[5:6])
    except Problem as problem:
        print('E', problem, flush=True)
        sys.exit(1)
    except Exception as error:
        import traceback
        traceback.print_exc(file=sys.stdout)
        print('E The build stopped unexpectedly:', error, flush=True)
        sys.exit(1)
