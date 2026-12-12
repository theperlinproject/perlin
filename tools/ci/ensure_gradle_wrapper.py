#!/usr/bin/env python3
"""Restore the pinned Gradle wrapper in source-only checkouts before running it."""
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import time
import urllib.request
import zipfile

VERSION = "8.12"
WRAPPER_SHA256 = "2db75c40782f5e8ba1fc278a5574bab070adccb2d21ca5a6e5ed840888448046"
DISTRIBUTION_SHA256 = "7a00d51fb93147819aab76024feece20b6b84e420694101f276be952e08bef03"
URL = "https://raw.githubusercontent.com/gradle/gradle/v8.12.0/gradle/wrapper/gradle-wrapper.jar"
ROOT = Path(__file__).resolve().parents[2]
MAX_BYTES = 1024 * 1024


def validate(data):
    if hashlib.sha256(data).hexdigest() != WRAPPER_SHA256:
        raise ValueError("Gradle wrapper SHA-256 mismatch; refusing to execute it")
    from io import BytesIO
    with zipfile.ZipFile(BytesIO(data)) as jar:
        if "org/gradle/wrapper/GradleWrapperMain.class" not in jar.namelist():
            raise ValueError("Gradle wrapper main class is missing")


def download():
    request = urllib.request.Request(URL, headers={"User-Agent": "Perlin-build/gradle-wrapper"})
    with urllib.request.urlopen(request, timeout=30) as response:
        data = response.read(MAX_BYTES + 1)
    if len(data) > MAX_BYTES:
        raise ValueError("Gradle wrapper download exceeds size limit")
    return data


def ensure(root=ROOT):
    wrapper = root / "platforms/android/gradle/wrapper"
    properties = (wrapper / "gradle-wrapper.properties").read_text(encoding="utf-8")
    if f"distributionUrl=https\\://services.gradle.org/distributions/gradle-{VERSION}-bin.zip" not in properties.splitlines():
        raise ValueError("Unexpected Gradle distribution URL; update the wrapper pins together")
    if f"distributionSha256Sum={DISTRIBUTION_SHA256}" not in properties.splitlines():
        raise ValueError("Missing or incorrect Gradle distribution checksum")
    jar = wrapper / "gradle-wrapper.jar"
    if jar.is_file():
        validate(jar.read_bytes())
        print(f"Gradle {VERSION} wrapper checksum verified")
        return
    for attempt in range(3):
        try:
            data = download()
            break
        except OSError as exc:
            if attempt == 2:
                raise RuntimeError(f"Unable to download Gradle {VERSION} wrapper: {exc}") from exc
            time.sleep(2 ** attempt)
    validate(data)
    # Only expose the complete, validated binary, even with concurrent builds.
    with tempfile.NamedTemporaryFile(dir=wrapper, prefix=".gradle-wrapper-", delete=False) as temp:
        path = Path(temp.name)
        try:
            temp.write(data)
            temp.close()
            os.replace(path, jar)
        finally:
            path.unlink(missing_ok=True)
    print(f"Restored and verified Gradle {VERSION} wrapper")


if __name__ == "__main__":
    try:
        ensure()
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile) as exc:
        sys.exit(f"Gradle wrapper: {exc}")
