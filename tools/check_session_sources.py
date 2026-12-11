#!/usr/bin/env python3
"""Check direct logging dependencies of the split Java session sources.

These translation units must not rely on an unrelated header to declare Log.
This inexpensive preflight complements (and does not replace) compiling them.
"""

import re
import sys
from pathlib import Path


LOG_CALL = re.compile(r"\bLog\s*\(")
LOG_INCLUDE = re.compile(r'^\s*#\s*include\s+"util/Log\.hpp"\s*$', re.M)
COMMENTS_AND_LITERALS = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', re.S
)


def missing_log_include(source: str) -> bool:
    # Keep quoted header names but discard comments before checking includes.
    uncommented = COMMENTS_AND_LITERALS.sub(
        lambda match: "\n" * match.group().count("\n") + " "
        if match.group().startswith(("//", "/*")) else match.group(), source
    )
    # Ignore string/character literals when looking for actual function calls.
    return not LOG_INCLUDE.search(uncommented) and bool(
        LOG_CALL.search(COMMENTS_AND_LITERALS.sub(" ", uncommented))
    )


def check(root: Path) -> list[str]:
    directory = root / "src/client/systems/multiplayer"
    sources = sorted((directory / "java").rglob("*.cpp"))
    return [str(path.relative_to(root)) for path in sources
            if missing_log_include(path.read_text(encoding="utf-8"))]


if __name__ == "__main__":
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
    failures = check(root)
    for source in failures:
        print(f'{source}: Log requires a direct #include "util/Log.hpp"')
    if not failures:
        print("Java session logging dependencies verified")
    sys.exit(bool(failures))
