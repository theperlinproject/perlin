#!/usr/bin/env python3
"""Test the release signing guard with real keystores and APK metadata fixtures."""
import base64
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/package'))
import android_signing as signing

CERT = 'ab' * 32
OTHER_CERT = 'cd' * 32
BADGING = "package: name='io.perlin.client' versionCode='123' versionName='1.0.123'\n"


def certificate_output(cert):
    return f'Signer #1 certificate DN: CN=Perlin\nSigner #1 certificate SHA-256 digest: {cert}\n'


class IdentityTests(unittest.TestCase):
    def test_valid_identity(self):
        self.assertEqual(signing.verify_identity(BADGING, certificate_output(CERT), 123, CERT), CERT)
        self.assertEqual(signing.verify_identity(BADGING, certificate_output(CERT), 123), CERT)

    def test_fingerprint_format(self):
        self.assertEqual(signing.fingerprint(':'.join(['AB'] * 32)), CERT)
        for invalid in ('', 'bad', 'z' * 64, 'ab' * 33):
            with self.assertRaises(ValueError):
                signing.fingerprint(invalid)

    def test_wrong_package_version_or_key(self):
        for badging, certs, version, expected in (
            (BADGING.replace('io.perlin.client', 'io.other.client'), certificate_output(CERT), 123, CERT),
            (BADGING, certificate_output(CERT), 124, CERT),
            (BADGING, certificate_output(CERT), 122, CERT),
            (BADGING, certificate_output(OTHER_CERT), 123, CERT),
            (BADGING, '', 123, CERT),
            (BADGING, certificate_output(CERT) + certificate_output(OTHER_CERT).replace('#1', '#2'), 123, CERT),
            ('', certificate_output(CERT), 123, CERT),
        ):
            with self.subTest(badging=badging, certs=certs, version=version, expected=expected):
                with self.assertRaises(ValueError):
                    signing.verify_identity(badging, certs, version, expected)

    def test_version_limits(self):
        for invalid in (0, -1, 2100000001):
            with self.assertRaises(ValueError):
                signing.version_code(invalid)
        self.assertEqual(signing.version_code(1), 1)
        self.assertEqual(signing.version_code(2100000000), 2100000000)

    def test_missing_signing_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / 'release.jks'
            with self.assertRaisesRegex(ValueError, 'Missing Android release signing configuration'):
                signing.prepare(dest, {})
            self.assertFalse(dest.exists())

    def test_workflow_separates_public_and_development_builds(self):
        workflow = (ROOT / '.github/workflows/build.yml').read_text().split('  android:\n', 1)[1].split('\n  ios:\n', 1)[0]
        self.assertIn("github.event_name != 'pull_request' && (startsWith(github.ref, 'refs/tags/v') || github.ref == 'refs/heads/main')", workflow)
        self.assertIn("if: env.PERLIN_ANDROID_PUBLISH == 'true'", workflow)
        self.assertIn('if [ "$PERLIN_ANDROID_PUBLISH" != true ]; then\n            args+=(-PallowDebugReleaseSigning=true)', workflow)
        self.assertIn('if [ "$PERLIN_ANDROID_PUBLISH" = true ]; then args+=(--require-pinned-cert); fi', workflow)
        self.assertIn('-PappVersionCode="$GITHUB_RUN_NUMBER"', workflow)
        self.assertIn('--version-code "$GITHUB_RUN_NUMBER"', workflow)
        self.assertLess(workflow.index('android_signing.py "${args[@]}"'), workflow.index('actions/upload-artifact'))
        gradle = (ROOT / 'platforms/android/app/build.gradle').read_text()
        self.assertIn("applicationId 'io.perlin.client'", gradle)
        self.assertIn('else if (allowDebugReleaseSigning)', gradle)
        self.assertIn('if (!hasReleaseSigning && !allowDebugReleaseSigning)', gradle)
        self.assertIn('dependsOn checkReleaseSigning', gradle)


@unittest.skipUnless(shutil.which('keytool'), 'Java keytool is not installed')
class KeystoreTests(unittest.TestCase):
    def test_prepare_and_reject_replacement(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'source.jks'
            # This key is disposable test data, never a production signing key.
            env = {**os.environ, 'ANDROID_KEYSTORE_PASSWORD': 'test-password',
                   'ANDROID_KEY_ALIAS': 'test', 'ANDROID_KEY_PASSWORD': 'test-password'}
            subprocess.run(['keytool', '-genkeypair', '-keyalg', 'RSA', '-keysize', '2048',
                            '-validity', '30', '-dname', 'CN=Disposable test', '-alias', 'test',
                            '-keystore', str(source), '-storepass:env', 'ANDROID_KEYSTORE_PASSWORD',
                            '-keypass:env', 'ANDROID_KEY_PASSWORD'], env=env, check=True, capture_output=True)
            cert = subprocess.check_output(['keytool', '-exportcert', '-keystore', str(source),
                                            '-alias', 'test', '-storepass:env', 'ANDROID_KEYSTORE_PASSWORD'], env=env)
            env['ANDROID_SIGNING_CERT_SHA256'] = hashlib.sha256(cert).hexdigest()
            env['ANDROID_KEYSTORE_BASE64'] = base64.b64encode(source.read_bytes()).decode()
            dest = Path(tmp) / 'release.jks'
            self.assertEqual(signing.prepare(dest, env), env['ANDROID_SIGNING_CERT_SHA256'])
            self.assertEqual(dest.read_bytes(), source.read_bytes())
            if os.name != 'nt':
                self.assertEqual(dest.stat().st_mode & 0o777, 0o600)
            with self.assertRaises(FileExistsError):
                signing.prepare(dest, env)
            self.assertTrue(dest.exists())
            dest.unlink()
            for changed in ({'ANDROID_SIGNING_CERT_SHA256': OTHER_CERT},
                            {'ANDROID_KEYSTORE_PASSWORD': 'wrong-password'},
                            {'ANDROID_KEY_ALIAS': 'missing'},
                            {'ANDROID_KEYSTORE_BASE64': 'not a keystore!'}):
                with self.subTest(changed=changed):
                    with self.assertRaises(ValueError):
                        signing.prepare(dest, {**env, **changed})
                    self.assertFalse(dest.exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
