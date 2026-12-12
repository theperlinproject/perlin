#!/usr/bin/env python3
"""Format first-party C and C++ sources using the repository's clang-format style."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SOURCE_ROOTS = (ROOT / "src", ROOT / "tests", ROOT / "tools")
EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".mm"}
# Generated protocol codecs live in the build tree. These tracked files
# contain generated or bundled data rather than hand-written implementation.
EXCLUDED = {
    ROOT / "src/network/CaBundle.cpp",
    ROOT / "src/client/systems/text/JavaFont189.hpp",
    ROOT / "src/network/java/1.12.2/Java1122Sounds.hpp",
    ROOT / "src/network/java/1.8.9/JavaCreative189.hpp",
}
EXCLUDED_DIRS = {".git", "build", "generated", "third_party", "thirdparty", "vendor", "fixtures"}


def sources(paths):
    selected = set()
    for entry in paths:
        path = Path(entry)
        path = (ROOT / path).resolve()
        if not any(path.is_relative_to(base) for base in SOURCE_ROOTS):
            raise ValueError(f"not a first-party source path: {entry}")
        if not path.exists():
            raise ValueError(f"path not found: {entry}")
        for candidate in path.rglob("*") if path.is_dir() else [path]:
            candidate = candidate.resolve()
            if not any(candidate.is_relative_to(base) for base in SOURCE_ROOTS):
                continue
            if not candidate.is_file() or candidate.suffix.lower() not in EXTENSIONS:
                continue
            if candidate in EXCLUDED or EXCLUDED_DIRS.intersection(candidate.relative_to(ROOT).parts):
                continue
            selected.add(candidate.relative_to(ROOT).as_posix())
    return sorted(selected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", help="Files or directories under src, tests or tools")
    parser.add_argument("--check", action="store_true", help="Check without modifying files")
    parser.add_argument("--clang-format", default="clang-format", help="Formatter executable")
    args = parser.parse_args()
    formatter = shutil.which(args.clang_format)
    if not formatter:
        parser.error("clang-format was not found; install version 17 or newer or pass --clang-format")
    try:
        files = sources(args.paths)
    except ValueError as exc:
        parser.error(str(exc))
    if not files:
        parser.error("no eligible first-party source files")

    flags = ["--dry-run", "--Werror"] if args.check else ["-i"]
    failed = False
    # Use short batches to stay within Windows command-line length limits.
    for start in range(0, len(files), 25):
        result = subprocess.run(
            [formatter, "--style=file", *flags, *files[start:start + 25]], cwd=ROOT
        )
        failed |= result.returncode != 0
    action = "Checked" if args.check else "Formatted"
    print(f"{action} {len(files)} first-party source files")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
