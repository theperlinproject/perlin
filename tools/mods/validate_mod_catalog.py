#!/usr/bin/env python3
"""Validate a static Perlin mod catalog before publishing it to a static host."""
import argparse
import json
import re
from pathlib import Path
from urllib.parse import urlsplit


def validate(doc):
    if not isinstance(doc, dict) or type(doc.get('schema')) is not int or doc['schema'] != 1:
        raise ValueError('unsupported catalog schema')
    mods = doc.get('mods')
    if not isinstance(mods, list) or len(mods) > 10000:
        raise ValueError('invalid mods array')
    seen = set()
    for m in mods:
        if not isinstance(m, dict):
            raise ValueError('mod must be an object')
        def string(key, limit):
            v = m.get(key)
            if not isinstance(v, str) or not v.strip() or len(v) > limit:
                raise ValueError(f'invalid {key}')
            return v
        ident, version = string('id', 128), string('version', 64)
        if not re.fullmatch(r'[a-z0-9][a-z0-9_.-]*', ident) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_.+-]*', version):
            raise ValueError('invalid id or version')
        if (ident, version) in seen:
            raise ValueError('duplicate mod version')
        seen.add((ident, version))
        string('name', 128)
        string('description', 4096)
        for key, limit in [('api_revision', 65535), ('bytes', 64 * 1024 * 1024)]:
            if type(m.get(key)) is not int or not 0 < m[key] <= limit:
                raise ValueError(f'invalid {key}')
        if not re.fullmatch(r'[0-9a-f]{64}', string('sha256', 64)):
            raise ValueError('invalid sha256')
        url = urlsplit(string('url', 2048))
        if (url.scheme != 'https' or url.netloc != 'github.com' or url.query or url.fragment or
                not re.fullmatch(r'/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+/releases/download/[A-Za-z0-9_.+-]+/[A-Za-z0-9_.+-]+', url.path) or
                any(x in ('.', '..') for x in url.path.split('/'))):
            raise ValueError('expected a versioned HTTPS GitHub release asset URL')
        deps = m.get('dependencies', [])
        if not isinstance(deps, list) or len(deps) > 64:
            raise ValueError('invalid dependencies')
        keys = set()
        for d in deps:
            if not isinstance(d, dict) or set(d) != {'id', 'version'} or not isinstance(d['id'], str) or not isinstance(d['version'], str):
                raise ValueError('invalid dependency')
            key = (d['id'], d['version'])
            if key in keys or key == (ident, version):
                raise ValueError('duplicate or self dependency')
            keys.add(key)
    for m in mods:
        for d in m.get('dependencies', []):
            if (d['id'], d['version']) not in seen:
                raise ValueError('missing dependency version')
    return len(mods)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('catalog', type=Path)
    args = parser.parse_args()
    try:
        if args.catalog.stat().st_size > 16 * 1024 * 1024:
            raise ValueError('catalog exceeds 16 MiB')
        print(f'Validated {validate(json.loads(args.catalog.read_text(encoding="utf-8")))} mod versions')
    except (ValueError, OSError) as e:
        parser.exit(1, f'{e}\n')
