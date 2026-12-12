#!/usr/bin/env python3
"""Exercise recovery, integrity checking and fail-closed behavior without networking."""
import hashlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("wrapper", ROOT / "tools/ci/ensure_gradle_wrapper.py")
wrapper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wrapper)


class WrapperTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.dir = self.root / "platforms/android/gradle/wrapper"
        self.dir.mkdir(parents=True)
        self.props = self.dir / "gradle-wrapper.properties"
        self.props.write_bytes((ROOT / "platforms/android/gradle/wrapper/gradle-wrapper.properties").read_bytes())
        self.jar = self.dir / "gradle-wrapper.jar"
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as z:
            z.writestr("org/gradle/wrapper/GradleWrapperMain.class", b"fixture only")
        self.data = buffer.getvalue()
        self.digest = hashlib.sha256(self.data).hexdigest()
        self.pins = patch.object(wrapper, "WRAPPER_SHA256", self.digest)
        self.pins.start()
        self.addCleanup(self.pins.stop)

    def test_restore_and_reuse(self):
        with patch.object(wrapper, "download", return_value=self.data) as fetch:
            wrapper.ensure(self.root)
            self.assertEqual(self.jar.read_bytes(), self.data)
            wrapper.ensure(self.root)
            fetch.assert_called_once()

    def test_reject_bad_download(self):
        with patch.object(wrapper, "download", return_value=b"not the wrapper"):
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                wrapper.ensure(self.root)
        self.assertFalse(self.jar.exists())

    def test_reject_existing_corruption(self):
        self.jar.write_bytes(b"corrupt")
        with patch.object(wrapper, "download") as fetch:
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                wrapper.ensure(self.root)
            fetch.assert_not_called()

    def test_reject_mismatched_distribution(self):
        self.props.write_text("distributionUrl=https://example.com/wrong.zip\n")
        with patch.object(wrapper, "download") as fetch:
            with self.assertRaisesRegex(ValueError, "distribution URL"):
                wrapper.ensure(self.root)
            fetch.assert_not_called()

    def test_retry_network_only(self):
        with patch.object(wrapper, "download", side_effect=[OSError("network"), self.data]) as fetch, patch.object(wrapper.time, "sleep"):
            wrapper.ensure(self.root)
            self.assertEqual(fetch.call_count, 2)


if __name__ == "__main__":
    unittest.main()
