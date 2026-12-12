#!/usr/bin/env python3
"""Dependency-free checks of the actual ABI module and release APK validator."""
import importlib.util
import pathlib
import struct
import subprocess
import tempfile
import unittest
import warnings
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

def load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools/package' / (name + '.py'))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod

validator = load('check_android_apk')
metadata = load('downloads_json')

class AndroidAbi(unittest.TestCase):
    def fixture(self, abi, ptr, should_pass, checks='', android=True, host_flags=''):
        with tempfile.TemporaryDirectory() as tmp:
            script = pathlib.Path(tmp) / 'test.cmake'
            script.write_text(f'''cmake_minimum_required(VERSION 3.28)
{host_flags}
set(ANDROID {'ON' if android else 'OFF'})
set(ANDROID_ABI "{abi}")
set(CMAKE_SIZEOF_VOID_P {ptr})
include("{ROOT.as_posix()}/cmake/PerlinAndroidAbi.cmake")
include("{ROOT.as_posix()}/cmake/PerlinGraphicsBackends.cmake")
{checks}
''')
            result = subprocess.run(['cmake', '-P', str(script)], capture_output=True, text=True)
            self.assertEqual(result.returncode == 0, should_pass, result.stdout + result.stderr)

    def test_arm32(self):
        self.fixture('armeabi-v7a', 4, True, '''if(NOT PERLIN_ANDROID_ARM32 OR CONDUIT_VULKAN OR NOT CONDUIT_GLES OR CONDUIT_STREAMLINE OR NOT PERLIN_ANDROID_UPDATE_ASSET STREQUAL "Perlin-android-arm32.apk")
message(FATAL_ERROR "bad ARM32 selection")
endif()''')

    def test_arm64(self):
        self.fixture('arm64-v8a', 8, True, '''if(PERLIN_ANDROID_ARM32 OR NOT CONDUIT_VULKAN OR NOT CONDUIT_GLES OR NOT PERLIN_ANDROID_UPDATE_ASSET STREQUAL "Perlin.apk")
message(FATAL_ERROR "bad ARM64 selection")
endif()''')

    def test_x64(self):
        self.fixture('x86_64', 8, True, '''if(PERLIN_ANDROID_ARM32 OR NOT CONDUIT_VULKAN OR NOT CONDUIT_GLES OR NOT PERLIN_ANDROID_UPDATE_ASSET STREQUAL "Perlin-android-x64.apk")
message(FATAL_ERROR "bad x64 selection")
endif()''')

    def test_android_gles_default_is_independent_of_script_host(self):
        for host in ('APPLE', 'WIN32'):
            self.fixture('arm64-v8a', 8, True, """if(NOT CONDUIT_GLES)
message(FATAL_ERROR "Android missing GLES fallback")
endif()""", host_flags=f'set({host} ON)')

    def test_mismatched_toolchains(self):
        self.fixture('armeabi-v7a', 8, False)
        self.fixture('arm64-v8a', 4, False)
        self.fixture('x86_64', 4, False)
        self.fixture('x86', 4, False)
        self.fixture('', 8, False)

    def test_desktop(self):
        self.fixture('', 8, True, '''if(PERLIN_ANDROID_ARM32 OR DEFINED PERLIN_ANDROID_UPDATE_ASSET)
message(FATAL_ERROR "desktop changed")
endif()''', android=False)

    @staticmethod
    def elf(abi):
        c, m, size = validator.ABIS[abi]
        h = bytearray(size)
        h[:7] = b'\x7fELF' + bytes((c, 1, 1))
        struct.pack_into('<HHI', h, 16, 3, m, 1)
        struct.pack_into('<H', h, 40 if c == 1 else 52, size)
        return bytes(h)

    def apk(self, abi, edit=None, valid=True, duplicate=False):
        prefix = f'lib/{abi}/'
        files = {prefix+'libmain.so': self.elf(abi), prefix+'libSDL3.so': self.elf(abi),
                 'AndroidManifest.xml': b'manifest', 'assets/assets-manifest.json': b'{}'}
        if edit:
            edit(files)
        with tempfile.TemporaryDirectory() as tmp:
            apk = pathlib.Path(tmp) / 'test.apk'
            with zipfile.ZipFile(apk, 'w') as z:
                for n, data in files.items():
                    z.writestr(n, data)
                if duplicate:
                    with warnings.catch_warnings():
                        warnings.simplefilter('ignore', UserWarning)
                        z.writestr(prefix+'libmain.so', self.elf(abi))
            if valid:
                self.assertEqual(validator.check(apk, abi), 2)
            else:
                with self.assertRaises(ValueError):
                    validator.check(apk, abi)

    def test_apk_payloads(self):
        for abi in validator.ABIS:
            self.apk(abi)
            p = f'lib/{abi}/libmain.so'
            other = next(a for a in validator.ABIS if a != abi)
            for edit in (lambda f: f.pop(p),
                         lambda f: f.pop('assets/assets-manifest.json'),
                         lambda f: f.update({p: self.elf(other)}),
                         lambda f: f.update({p: b'\x7fELF'}),
                         lambda f: f.update({f'lib/{other}/libextra.so': self.elf(other)}),
                         lambda f: f.update({p: f[p][:18] + b'\0\0' + f[p][20:]})):
                self.apk(abi, edit, False)
            self.apk(abi, valid=False, duplicate=True)
            for other in validator.ABIS:
                if other != abi:
                    self.apk(abi, lambda f: f.update({p: self.elf(other)}), False)
                    self.apk(abi, lambda f: f.update({f'lib/{other}/libextra.so': self.elf(other)}), False)

    def test_release_names(self):
        self.assertEqual(metadata.describe('Perlin.apk')[:3], ('android', 'arm64', 'apk'))
        self.assertEqual(metadata.describe('Perlin-android-arm32.apk')[:3], ('android', 'arm32', 'apk'))
        self.assertEqual(metadata.describe('Perlin-android-x64.apk')[:3], ('android', 'x64', 'apk'))

if __name__ == '__main__':
    unittest.main(verbosity=2)
