#!/usr/bin/env python3
"""Regression tests for SDK extraction, platform recipes and cache validation."""
import argparse
import importlib.util
import io
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('build_ffmpeg', ROOT / 'tools/ci/build_ffmpeg.py')
ff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ff)


def args(target, arch, **kw):
    base = dict(target=target, arch=arch, cc='cc', ar='ar', ranlib='ranlib',
                nm='', sysroot='/sdk', deployment='15.0', uwp_nasm=True)
    base.update(kw)
    return argparse.Namespace(**base)


def make_tar(path, extra=None):
    root = f'ffmpeg-{ff.VERSION}'
    with tarfile.open(path, 'w:xz') as tf:
        directory = tarfile.TarInfo(root)
        directory.type = tarfile.DIRTYPE
        directory.mode = 0o755
        tf.addfile(directory)
        script = tarfile.TarInfo(f'{root}/configure')
        script.mode = 0o755
        content = b'#!/bin/sh\nexit 0\n'
        script.size = len(content)
        tf.addfile(script, io.BytesIO(content))
        if extra:
            tf.addfile(extra, io.BytesIO(b''))


class ExtractionTests(unittest.TestCase):
    def test_symlinked_temp_ancestor(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            actual = base / 'private-var'
            actual.mkdir()
            alias = base / 'var'
            try:
                alias.symlink_to(actual, target_is_directory=True)
            except (OSError, NotImplementedError):
                self.skipTest('directory symlinks not available on this host')
            dest = alias / 'tmp'
            dest.mkdir()
            archive = base / 'ffmpeg.tar.xz'
            make_tar(archive)
            entry = dest / f'ffmpeg-{ff.VERSION}'
            # This was the exact comparison that failed on macOS.
            self.assertFalse(entry.resolve().is_relative_to(dest))
            src = ff.extract_source(archive, dest)
            self.assertEqual(src, entry.resolve())
            self.assertTrue((src / 'configure').is_file())

    def test_reject_unsafe_entries_before_extraction(self):
        root = f'ffmpeg-{ff.VERSION}'
        cases = [(f'{root}/../../outside', tarfile.REGTYPE), ('/outside', tarfile.REGTYPE),
                 (f'{root}/escape\\outside', tarfile.REGTYPE), ('C:/outside', tarfile.REGTYPE),
                 (f'{root}/sym', tarfile.SYMTYPE), (f'{root}/hard', tarfile.LNKTYPE),
                 (f'{root}/device', tarfile.CHRTYPE), ('unexpected/configure', tarfile.REGTYPE)]
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            for i, (name, kind) in enumerate(cases):
                with self.subTest(name=name):
                    dest = base / str(i)
                    dest.mkdir()
                    entry = tarfile.TarInfo(name)
                    entry.type = kind
                    entry.linkname = '../../outside'
                    archive = base / f'{i}.tar.xz'
                    make_tar(archive, entry)
                    with self.assertRaises(ValueError):
                        ff.extract_source(archive, dest)
                    self.assertEqual(list(dest.iterdir()), [])


class RecipeTests(unittest.TestCase):
    @patch.object(ff.shutil, 'which', return_value='/usr/bin/nasm')
    def test_android_x86_pic_without_legacy_inline_asm(self, _):
        for arch in ('x86_64', 'x86', 'i686'):
            flags, desktop = ff.configuration(args('android', arch))
            self.assertFalse(desktop)
            self.assertIn('--enable-pic', flags)
            self.assertIn('--extra-cflags=-fPIC', flags)
            self.assertIn('--disable-inline-asm', flags)
            if arch != 'i686':
                self.assertNotIn('--disable-x86asm', flags)
            self.assertIn('--enable-mediacodec', flags)
            self.assertIn('--enable-bsf=h264_metadata,hevc_metadata,extract_extradata', flags)

    def test_android_arm_preserves_neon(self):
        for arch in ('arm64-v8a', 'armeabi-v7a'):
            flags, _ = ff.configuration(args('android', arch))
            self.assertIn('--extra-cflags=-fPIC', flags)
            self.assertNotIn('--disable-inline-asm', flags)
            self.assertNotIn('--disable-asm', flags)
            if arch == 'armeabi-v7a':
                self.assertIn('--enable-neon', flags)

    def test_ios_and_web(self):
        flags, desktop = ff.configuration(args('ios', 'arm64'))
        self.assertFalse(desktop)
        self.assertIn('--enable-videotoolbox', flags)
        self.assertIn('--arch=aarch64', flags)
        self.assertIn('--disable-programs', flags)
        self.assertTrue(any('-miphoneos-version-min=15.0' in s for s in flags))
        flags, desktop = ff.configuration(args('web', 'wasm32'))
        self.assertFalse(desktop)
        self.assertIn('--disable-asm', flags)
        self.assertIn('--extra-cflags=-pthread -msimd128', flags)

    def test_uwp_recipe(self):
        flags, desktop = ff.configuration(args('uwp', 'x64'))
        self.assertFalse(desktop)
        for flag in ('--toolchain=msvc', '--target-os=win32', '--arch=x86_64',
                     '--enable-static', '--enable-w32threads', '--disable-programs',
                     '--disable-mediafoundation', '--disable-d3d11va', '--disable-d3d12va',
                     '--disable-network', '--cc=cl.exe', '--ar=lib.exe', '--extra-ldflags=-APPCONTAINER'):
            self.assertIn(flag, flags)
        self.assertNotIn('--enable-pthreads', flags)
        self.assertNotIn('--disable-x86asm', flags)
        self.assertTrue(any('WINAPI_FAMILY=WINAPI_FAMILY_APP' in s and '-MD' in s for s in flags))
        self.assertIn('--disable-x86asm', ff.configuration(args('uwp', 'x64', uwp_nasm=False))[0])

    def test_all_targets_build_only_libraries(self):
        for target, arch in (('native', 'x86_64'), ('native', 'arm64'), ('web', 'wasm32'),
                             ('android', 'x86_64'), ('android', 'arm64-v8a'),
                             ('ios', 'arm64'), ('windows', 'x64'), ('windows', 'arm64'), ('uwp', 'x64')):
            with self.subTest(target=target, arch=arch):
                flags, builds_program = ff.configuration(args(target, arch))
                self.assertFalse(builds_program)
                self.assertIn('--disable-programs', flags)
                self.assertIn('--enable-static', flags)
                self.assertIn('--disable-shared', flags)
                self.assertNotIn('--enable-ffmpeg', flags)
                self.assertNotIn('--enable-gpl', flags)
                self.assertNotIn('--enable-nonfree', flags)

    def test_desktop_windows_runtime_and_media_foundation(self):
        for arch, normalized in (('x64', 'x86_64'), ('arm64', 'aarch64')):
            flags, _ = ff.configuration(args('windows', arch))
            self.assertIn('--toolchain=msvc', flags)
            self.assertIn('--arch=' + normalized, flags)
            self.assertIn('--enable-mediafoundation', flags)
            self.assertIn('--enable-encoder=h264_mf,hevc_mf', flags)
            self.assertNotIn('--enable-pthreads', flags)
            self.assertTrue(any(s.startswith('--extra-cflags=-MT ') for s in flags))
        flags, _ = ff.configuration(args('windows', 'x64', runtime='MTd'))
        self.assertTrue(any(s.startswith('--extra-cflags=-MTd ') for s in flags))

    def test_cmake_and_windows_ci_no_standalone_bundle(self):
        cmake = (ROOT / 'cmake/PerlinFFmpeg.cmake').read_text()
        self.assertNotIn('file(DOWNLOAD', cmake)
        self.assertNotIn('install(PROGRAMS', cmake)
        self.assertNotIn('PERLIN_FFMPEG_EXE', cmake)
        self.assertIn('set(_target windows)', cmake)
        self.assertIn('target_link_libraries(Perlin PRIVATE perlin_ffmpeg_sdk)', cmake)
        workflow = (ROOT / '.github/workflows/build.yml').read_text()
        self.assertIn('steps.native-ffmpeg-msys.outputs.msys2-location', workflow)
        self.assertIn('steps.arm-ffmpeg-msys.outputs.msys2-location', workflow)
        self.assertNotIn('install_ffmpeg_windows.ps1 -Triplet', workflow)
        self.assertNotIn('-name ffmpeg.exe', workflow)
        query = (ROOT / 'src/client/systems/replay/Ffmpeg.cpp').read_text().split('Catalog QueryPreferred() {', 1)[1].split('}', 1)[0]
        embedded_return = re.search(r'if\s*\(embedded\.available\)\s*return\s+embedded;', query)
        self.assertIsNotNone(embedded_return)
        self.assertLess(embedded_return.start(), query.index('FindExecutable()'))
        export = (ROOT / 'src/client/features/replay/StudioExport.cpp').read_text()
        self.assertIn('if (!activeMedia.empty()) {\n                if (catalog.builtin || !catalog.available)', export)

    @patch.object(ff, 'run')
    def test_desktop_windows_preflight_links_matching_runtime(self, run):
        with tempfile.TemporaryDirectory() as d:
            build = Path(d)
            prefix = build / 'sdk'
            (prefix / 'lib').mkdir(parents=True)
            for lib in ff.LIBS:
                (prefix / 'lib' / f'{lib}.lib').write_bytes(b'fixture')
            ff.windows_link_probe(prefix, build, 'MT')
            cmd = run.call_args.args[0]
            self.assertIn('/MT', cmd)
            self.assertIn('d3d11.lib', cmd)
            self.assertIn('mfplat.lib', cmd)
            self.assertNotIn('/APPCONTAINER', cmd)

    def test_uwp_package_calls_pinned_builder(self):
        script = (ROOT / 'platforms/xbox/Build-Uwp.ps1').read_text()
        self.assertIn('build_ffmpeg.py" --target uwp --arch x64', script)
        self.assertNotIn('install_ffmpeg_windows.ps1', script)
        self.assertIn('call "$vcvars" x64 store $SdkVersion', script)
        self.assertIn('-DFFMPEG_ROOT="$ffmpeg" -DPERLIN_REQUIRE_FFMPEG=ON', script)
        workflow = (ROOT / '.github/workflows/build.yml').read_text()
        self.assertIn('msys2/setup-msys2@v2', workflow)
        self.assertIn('PERLIN_MSYS2_ROOT: ${{ steps.ffmpeg-msys.outputs.msys2-location }}', workflow)

    @patch.object(ff, 'run')
    def test_android_preflight_links_shared_object(self, run):
        with tempfile.TemporaryDirectory() as d:
            build = Path(d)
            ff.android_shared_link_probe('ndk-clang', build / 'sdk', build)
            cmd = run.call_args.args[0]
            self.assertEqual(cmd[0], 'ndk-clang')
            self.assertIn('-shared', cmd)
            self.assertIn('-Wl,--no-undefined', cmd)
            self.assertIn(ff.ANDROID_HIDE_ARCHIVES, cmd)
            self.assertIn('-Wl,--whole-archive', cmd)
            self.assertIn('-Wl,--no-whole-archive', cmd)
            self.assertIn(build / 'sdk/lib/libswscale.a', cmd)
            self.assertIn('sws_getContext', (build / 'perlin_ffmpeg_link_probe.c').read_text())
            self.assertIn('av_tx_init', (build / 'perlin_ffmpeg_link_probe.c').read_text())

    def test_android_arm64_archive_relocation(self):
        clang, lld, ar = (shutil.which(x) for x in ('clang', 'ld.lld', 'llvm-ar'))
        if not all((clang, lld, ar)) or os.name == 'nt':
            self.skipTest('requires LLVM AArch64 assembler and linker')
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / 'tx.S').write_text('.text\n.global fft_neon\nfft_neon:\n'
                ' adrp x0, ff_tx_tab_32_float\n add x0, x0, :lo12:ff_tx_tab_32_float\n ret\n')
            (root / 'table.c').write_text('float ff_tx_tab_32_float[32];\n')
            (root / 'client.c').write_text('void perlin_jni_export(void) {}\n')
            for src, obj in [('tx.S', 'tx.o'), ('table.c', 'table.o'), ('client.c', 'client.o')]:
                subprocess.run([clang, '--target=aarch64-linux-gnu', '-fPIC', '-c', src, '-o', obj], cwd=root, check=True)
            subprocess.run([ar, 'rcs', 'libavutil.a', 'tx.o', 'table.o'], cwd=root, check=True)
            args = ['-shared', 'client.o', '--whole-archive', 'libavutil.a', '--no-whole-archive']
            bad = subprocess.run([lld, *args, '-o', 'bad.so'], cwd=root, capture_output=True, text=True)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn('R_AARCH64_ADR_PREL_PG_HI21', bad.stderr)
            self.assertIn('ff_tx_tab_32_float', bad.stderr)
            subprocess.run([lld, '--exclude-libs', ff.ANDROID_HIDE_ARCHIVES.split(',')[-1], *args,
                            '-o', 'fixed.so'], cwd=root, check=True)
            self.assertGreater((root / 'fixed.so').stat().st_size, 0)
            if shutil.which('readelf'):
                exports = subprocess.check_output(['readelf', '--dyn-syms', '--wide', 'fixed.so'], cwd=root, text=True)
                self.assertIn('perlin_jni_export', exports)
                self.assertNotIn('ff_tx_tab_32_float', exports)
        cmake = (ROOT / 'cmake/PerlinFFmpeg.cmake').read_text()
        self.assertIn('LINKER:--exclude-libs,' + ff.ANDROID_HIDE_ARCHIVES.split(',')[-1], cmake)

    def test_linux_tests_reuse_native_sdk(self):
        workflows = ROOT / '.github/workflows'
        build = (workflows / 'build.yml').read_text()
        ci = (workflows / 'ci.yml').read_text()
        native = re.search(r'^ +key: (ffmpeg-.*)$', build, re.M).group(1)
        linux = native.replace('${{ matrix.name }}', 'linux-x64')
        self.assertIn('key: ' + linux, ci)
        self.assertIn(linux.split('${{ github.run_id }}')[0] + '\n', ci)

    def test_workflows_refresh_stale_sdk_cache(self):
        for name in ('build.yml', 'ci.yml'):
            workflow = (ROOT / '.github/workflows' / name).read_text()
            self.assertIn('github.run_id }}-${{ github.run_attempt }}', workflow)
            self.assertIn('Reset FFmpeg rebuild marker', workflow)
            self.assertIn('find .ffmpeg-cache -type f -name .rebuilt', workflow)
            self.assertNotIn("steps.ffmpeg-cache.outputs.cache-hit != 'true'", workflow)
            # CMake packaging changes must not force a fresh FFmpeg build.
            # The SDK builder validates its own compiler/SDK/recipe fingerprint.
            keys = re.findall(r'^ +restore-keys: \|\n +(?P<exact>ffmpeg-.*)\n +(?P<fallback>ffmpeg-.*)$', workflow, re.M)
            expected = sum('key: ffmpeg-' in line and 'github.run_id' in line
                           for line in workflow.splitlines())
            self.assertEqual(len(keys), expected)
            for exact, fallback in keys:
                self.assertEqual(fallback, exact.split('${{ hashFiles(', 1)[0])

    @patch.object(ff, 'run')
    def test_uwp_preflight_links_appcontainer_dll(self, run):
        with tempfile.TemporaryDirectory() as d:
            build = Path(d)
            prefix = build / 'sdk'
            (prefix / 'lib').mkdir(parents=True)
            for lib in ff.LIBS:
                (prefix / 'lib' / f'lib{lib}.a').write_bytes(b'fixture')
            ff.uwp_shared_link_probe(prefix, build)
            cmd = run.call_args.args[0]
            self.assertIn('/LD', cmd)
            self.assertIn('/APPCONTAINER', cmd)
            self.assertIn('WindowsApp.lib', cmd)
            self.assertIn(prefix / 'lib/libswscale.a', cmd)


class InstallTests(unittest.TestCase):
    def test_native_windows_paths_generate_valid_install_script(self):
        cmake = shutil.which('cmake')
        if not cmake:
            self.skipTest('requires CMake')
        # Exercise the actual module and generated install script, not just a
        # string assertion. Use native-style separators even on Linux CI.
        with tempfile.TemporaryDirectory(prefix='perlin ffmpeg install ') as d:
            base = Path(d).resolve()
            sdk = base / 'a perlin' / '.ffmpeg-cache' / '7.1.6-windows-x64-fixture'
            (sdk / 'include/libavcodec').mkdir(parents=True)
            (sdk / 'include/libavcodec/avcodec.h').write_text('/* fixture */')
            (sdk / 'lib').mkdir()
            for name in ff.LIBS:
                (sdk / 'lib' / f'{name}.lib').write_bytes(b'fixture')
            native = sdk.as_posix().replace('/', chr(92))
            native_cache = sdk.parent.as_posix().replace('/', chr(92))
            for discovered, license_dir in ((True, 'licenses'), (False, 'share/ffmpeg')):
                with self.subTest(discovered=discovered, license_dir=license_dir):
                    licenses = sdk / license_dir
                    licenses.mkdir(parents=True)
                    license_text = 'FFmpeg license fixture\n'
                    (licenses / 'COPYING.LGPLv2.1').write_text(license_text)
                    src = base / ('auto' if discovered else 'manual')
                    src.mkdir()
                    (src / 'dummy.c').write_text('void dummy(void) {}\n')
                    (src / 'tools/ci').mkdir(parents=True)
                    (src / 'tools/ci/build_ffmpeg.py').write_text(
                        'import sys\nif "--print-prefix" in sys.argv: print(' + repr(native) + ')\n')
                    (src / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.28)
project(FFmpegInstallFixture LANGUAGES C)
find_package(Threads REQUIRED)
add_library(Perlin STATIC EXCLUDE_FROM_ALL dummy.c)
set(CMAKE_CONFIGURATION_TYPES Release)
set(CMAKE_HOST_WIN32 TRUE)
set(Python3_EXECUTABLE [=[{Path(sys.executable).as_posix()}]=])
set(PERLIN_FFMPEG_CACHE [=[{native_cache}]=])
set(PERLIN_REQUIRE_FFMPEG ON)
set(FFMPEG_ROOT_DEBUG [=[{native}]=])
{'' if discovered else f'set(FFMPEG_ROOT [=[{native}]=])'}
include([=[{(ROOT / 'cmake/PerlinFFmpeg.cmake').as_posix()}]=])
if(NOT PERLIN_LIBAV_FOUND OR NOT FFMPEG_ROOT STREQUAL [=[{sdk.as_posix()}]=])
    message(FATAL_ERROR "SDK path not normalized: ${{FFMPEG_ROOT}}")
endif()
if(NOT FFMPEG_ROOT_DEBUG STREQUAL [=[{sdk.as_posix()}]=])
    message(FATAL_ERROR "Debug SDK path not normalized: ${{FFMPEG_ROOT_DEBUG}}")
endif()
if(NOT PERLIN_FFMPEG_CACHE STREQUAL [=[{sdk.parent.as_posix()}]=])
    message(FATAL_ERROR "SDK cache path not normalized: ${{PERLIN_FFMPEG_CACHE}}")
endif()
''')
                    build = src / 'build'
                    dist = src / 'dist with spaces'
                    for cmd in ([cmake, '-S', str(src), '-B', str(build)],
                                [cmake, '--install', str(build), '--config', 'Release', '--prefix', str(dist)]):
                        result = subprocess.run(cmd, capture_output=True, text=True)
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual((dist / 'ffmpeg-licenses/COPYING.LGPLv2.1').read_text(), license_text)
                    self.assertIn((licenses.as_posix() + '/'), (build / 'cmake_install.cmake').read_text())
                    shutil.rmtree(licenses)


class CacheTests(unittest.TestCase):
    def test_cache_lock_serializes_concurrent_builds(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'sdk.lock'
            first = threading.Event()
            entered = threading.Event()
            def contender():
                first.set()
                with ff.cache_lock(path):
                    entered.set()
            with ff.cache_lock(path):
                worker = threading.Thread(target=contender)
                worker.start()
                self.assertTrue(first.wait(2))
                self.assertFalse(entered.wait(0.15))
            worker.join(2)
            self.assertTrue(entered.is_set())
            self.assertFalse(worker.is_alive())

    @patch.object(ff, 'tool_version', return_value='fixture compiler 1.0')
    def test_same_sdk_is_prepared_only_once(self, _):
        with tempfile.TemporaryDirectory() as d:
            def build(a, windows, flags, key, cache, prefix, bash):
                (prefix / 'include/libavcodec').mkdir(parents=True)
                (prefix / 'include/libavcodec/avcodec.h').write_text('header')
                (prefix / 'lib').mkdir()
                for lib in ff.LIBS:
                    (prefix / 'lib' / f'lib{lib}.a').write_bytes(b'archive')
                (prefix / '.complete').write_text(key)
            argv = ['build_ffmpeg.py', '--target', 'android', '--arch', 'arm64-v8a', '--cache', d]
            with patch.object(sys, 'argv', argv), patch.object(ff, 'prepare_sdk', side_effect=build) as prepare:
                ff.main()
                ff.main()
                self.assertEqual(prepare.call_count, 1)

    def test_cache_requires_complete_nonempty_matching_sdk(self):
        with tempfile.TemporaryDirectory() as d:
            prefix = Path(d)
            (prefix / 'include/libavcodec').mkdir(parents=True)
            (prefix / 'lib').mkdir()
            (prefix / 'include/libavcodec/avcodec.h').write_text('header')
            for lib in ff.LIBS:
                (prefix / 'lib' / f'{lib}.lib').write_bytes(b'static lib')
            self.assertFalse(ff.sdk_complete(prefix, 'new'))
            marker = prefix / '.complete'
            marker.write_text('old\n')
            self.assertFalse(ff.sdk_complete(prefix, 'new'))
            marker.write_text('new\n')
            self.assertTrue(ff.sdk_complete(prefix, 'new'))
            self.assertFalse((prefix / 'bin').exists())
            (prefix / 'lib/avcodec.lib').write_bytes(b'')
            self.assertFalse(ff.sdk_complete(prefix, 'new'))


if __name__ == '__main__':
    unittest.main(verbosity=2)
