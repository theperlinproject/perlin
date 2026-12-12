#!/usr/bin/env python3
"""Exercise the actual Java migration implementation without an Android SDK."""
import pathlib
import shutil
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
javac, java = shutil.which('javac'), shutil.which('java')
if not javac or not java:
    print('JDK unavailable; Android migration JVM test skipped')
    sys.exit(77)
with tempfile.TemporaryDirectory() as directory:
    subprocess.run([javac, '-d', directory,
                    str(root / 'platforms/android/app/src/main/java/io/perlin/client/StorageMigration.java'),
                    str(root / 'tests/AndroidStorageMigrationSelfTest.java')], check=True)
    subprocess.run([java, '-cp', directory, 'io.perlin.client.AndroidStorageMigrationSelfTest'], check=True)
