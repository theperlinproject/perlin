#!/usr/bin/env python3
"""Resolve an explicit, exact-version mod selection without contacting a service."""
import argparse
import hashlib
import json
from pathlib import Path
from validate_mod_catalog import validate


def resolve(doc, selections, revision, installed=None):
    validate(doc)
    if not 1 <= revision <= 65535:
        raise ValueError('invalid host API revision')
    installed = installed or {}
    entries = {(m['id'], m['version']): m for m in doc['mods']}
    visiting, chosen, result = set(), {}, []
    # Iterative DFS avoids Python's recursion limit on large catalogs.
    stack = [(key, False) for key in reversed(list(selections))]
    while stack:
        key, finished = stack.pop()
        ident, version = key
        if finished:
            visiting.remove(key)
            m = entries[key]
            result.append(dict(m, action='keep' if installed.get(ident) == version else ('update' if ident in installed else 'install')))
            continue
        if key in visiting:
            raise ValueError(f'dependency cycle at {ident}@{version}')
        if ident in chosen:
            if chosen[ident] != version:
                raise ValueError(f'conflicting versions of {ident}')
            continue
        if key not in entries:
            raise ValueError(f'missing dependency {ident}@{version}')
        m = entries[key]
        if m['api_revision'] > revision:
            raise ValueError(f'{ident}@{version} requires API revision {m["api_revision"]}')
        chosen[ident] = version
        visiting.add(key)
        stack.append((key, True))
        stack.extend(((d['id'], d['version']), False) for d in reversed(m.get('dependencies', [])))
    return result


def verify_file(path, entry):
    path = Path(path)
    if path.stat().st_size != entry['bytes']:
        return False
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest() == entry['sha256']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('catalog', type=Path)
    parser.add_argument('--revision', type=int, required=True)
    parser.add_argument('--select', action='append', required=True, help='mod-id@version')
    parser.add_argument('--installed', type=Path, help='JSON mapping from mod ID to installed version')
    args = parser.parse_args()
    try:
        if args.catalog.stat().st_size > 16*1024*1024:
            raise ValueError('catalog exceeds 16 MiB')
        selection = [tuple(x.split('@', 1)) for x in args.select]
        installed = json.loads(args.installed.read_text()) if args.installed else {}
        if not isinstance(installed, dict):
            raise ValueError('invalid installed versions')
        print(json.dumps(resolve(json.loads(args.catalog.read_text()), selection, args.revision, installed), indent=2))
    except (ValueError, OSError) as exc:
        parser.exit(1, f'{exc}\n')
