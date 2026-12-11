import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    pack = root / 'fixture.zip'
    with zipfile.ZipFile(pack, 'w') as archive:
        archive.writestr('pack.mcmeta', '{"pack":{"description":"fixture","pack_format":4}}')
        archive.writestr('assets/minecraft/textures/block/stone.png', b'fixture texture')
    pack.with_suffix('.zip.sha1').write_text(hashlib.sha1(pack.read_bytes()).hexdigest())
    subprocess.run([sys.argv[1], str(pack), str(root / 'data')], check=True)
