import hashlib
import sys
import tempfile
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/mods'))
from resolve_mod_catalog import resolve, verify_file


def entry(id, version='1', deps=(), revision=8):
    return dict(id=id, version=version, name=id, description='Test', api_revision=revision, bytes=3,
                sha256=hashlib.sha256(b'abc').hexdigest(), url=f'https://github.com/example/{id}/releases/download/{version}/mod.zip',
                dependencies=[dict(id=a, version=b) for a,b in deps])


def check_fail(doc, keys, revision=8):
    try:
        resolve(doc, keys, revision)
    except ValueError:
        return
    raise AssertionError('invalid graph accepted')


a,b,c=entry('a', deps=[('b','1'),('c','1')]),entry('b',deps=[('c','1')]),entry('c')
doc=dict(schema=1,mods=[a,b,c,entry('c','2')])
plan=resolve(doc,[('a','1')],8,{'c':'1','b':'0'})
assert [(m['id'],m['action']) for m in plan]==[('c','keep'),('b','update'),('a','install')]
check_fail(doc,[('a','1'),('c','2')]);check_fail(doc,[('a','1')],7)
check_fail(dict(schema=1,mods=[a,b]),[('a','1')])
check_fail(dict(schema=1,mods=[entry('a',deps=[('b','1')]),entry('b',deps=[('a','1')])]),[('a','1')])
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)/'mod.zip';p.write_bytes(b'abc');assert verify_file(p,c)
    p.write_bytes(b'abd');assert not verify_file(p,c)
print('Mod catalog dependency order, conflicts, cycles, API compatibility and SHA-256 passed')
