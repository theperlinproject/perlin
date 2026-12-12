# Static mod catalog

Publish `mods-v1.json` on a static HTTPS host. Each entry uses an exact version, API revision, size, SHA-256 and a GitHub release asset URL. Optionally add `"dependencies": [{"id": "library", "version": "1.0.0"}]`. All referenced versions must appear in the catalog.

`python tools/mods/validate_mod_catalog.py tools/mods/mods-v1.json` validates the schema and dependency references.

`python tools/mods/resolve_mod_catalog.py tools/mods/mods-v1.json --revision 8 --select example@1.0.0` prints an ordered installation plan. `--installed installed.json` accepts a mapping from ID to version. `verify_file` checks length and SHA-256 before installation. This tool does not download or install code. Version selection is explicit; no version-range or automatic latest-version semantics are imposed.
