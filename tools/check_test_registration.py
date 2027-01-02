"""Find C++ regression suites accidentally omitted from full test builds."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
CASE = re.compile(r"^\s*(?:TEST(?:_F|_P)?|TYPED_TEST(?:_P)?)\s*\(", re.MULTILINE)


def main():
    manifests = (ROOT / "cmake/tests").glob("*.cmake")
    registered = set()
    for manifest in manifests:
        if manifest.name == "Standalone.cmake":
            continue
        for line in manifest.read_text(encoding="utf-8").splitlines():
            registered.update(re.findall(r"tests/[\w./+-]+\.cpp", line.partition("#")[0]))
    suites = {
        path.relative_to(ROOT).as_posix()
        for path in (ROOT / "tests").rglob("*.cpp")
        if CASE.search(path.read_text(encoding="utf-8"))
    }
    missing = sorted(suites - registered)
    for name in missing:
        print(f"{name} needs a full test target in cmake/tests", file=sys.stderr)
    print(f"{len(suites) - len(missing)} of {len(suites)} GoogleTest sources registered")
    return int(bool(missing) or not suites)


if __name__ == "__main__":
    sys.exit(main())
