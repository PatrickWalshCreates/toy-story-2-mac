# SPDX-License-Identifier: GPL-3.0-or-later
"""make_manifest.py <disc.iso>: writes Launcher/discs.json, the checksums of the supported disc's files and where each
belongs in the installed game. Developers only. It records no game content."""
import hashlib, json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from iso9660 import Disc

disc = Disc(sys.argv[1])
HD, CD = 'setup/toy2/hd/', 'setup/toy2/cd/'
EXE = HD + 'toy2.exe'
# what the installer puts on the hard disk (toy2.exe, data/), and what the game reads from the CD (music, films)
names = [EXE] + sorted(n for n in disc.files if n.startswith((HD, CD)) and n != EXE)
files = [[n, n[len(HD):] if n.startswith(HD) else 'cd/' + n[len(CD):], disc.files[n][1], hashlib.sha256(disc.read(n)).hexdigest()] for n in names]
game = dict(id='toy2', title='Toy Story 2', exe='toy2.exe', mark=HD + 'data/creatures.cfg', picture='setup/media/splash.bmp')
out = Path(__file__).parent.parent / 'Launcher/discs.json'
out.write_text('{"build": "dev", "game": ' + json.dumps(game)[:-1] + ', "files": [\n' + ',\n'.join(map(json.dumps, files)) + ']}}\n')
print(out, len(files))
