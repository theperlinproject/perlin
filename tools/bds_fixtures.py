"""Resolve and verify the official BDS archives used by the smoke suite."""

import hashlib
import json
from pathlib import Path
import re
import shutil
import tempfile
from urllib.request import Request, urlopen

from bedrock_update import configuration

ROOT = Path(__file__).resolve().parents[1]
MATRIX = ROOT / "tools/bedrock-smoke.json"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def archive_for(cache, distribution, version, expected):
    archive = cache / f"bds-{distribution}-{version}.zip"
    if archive.is_file() and digest(archive) == expected:
        return archive
    url = f"https://www.minecraft.net/bedrockdedicatedserver/bin-{distribution}/bedrock-server-{version}.zip?source=download"
    request = Request(url, headers={"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                                  "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"})
    with tempfile.TemporaryDirectory(dir=cache) as temporary:
        downloaded = Path(temporary) / "archive.zip"
        with urlopen(request, timeout=60) as response, downloaded.open("wb") as stream:
            shutil.copyfileobj(response, stream)
        if digest(downloaded) != expected:
            raise ValueError(f"BDS {version} ({distribution}) archive SHA-256 differs from the committed fixture")
        downloaded.replace(archive)
    return archive


def matrix_cases(cache, distribution):
    fixtures = json.loads(MATRIX.read_text(encoding="utf-8"))
    _, current, legacy = configuration(ROOT)
    protocols = {entry["protocol"] for entry in fixtures}
    supported_legacy = {protocol for protocol, _ in legacy}
    if current not in protocols or not protocols & supported_legacy or protocols - {current} - supported_legacy:
        raise ValueError("pin at least the current protocol and one configured legacy protocol in tools/bedrock-smoke.json")
    cache.mkdir(parents=True, exist_ok=True)
    cases = []
    for fixture in fixtures:
        version, protocol, expected = fixture["version"], fixture["protocol"], fixture["sha256"][distribution]
        if not re.fullmatch(r"\d+\.\d+\.\d+\.\d+", version) or not re.fullmatch(r"[a-f0-9]{64}", expected):
            raise ValueError(f"invalid BDS version or SHA-256 for protocol {protocol}")
        cases.append((version, protocol, archive_for(cache, distribution, version, expected)))
    return cases
