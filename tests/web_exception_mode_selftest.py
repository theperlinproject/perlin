#!/usr/bin/env python3
"""Exercise the real Emscripten driver before building Tint's dependencies.

The native-EH host links a Tint-style -fno-exceptions object that uses SjLj.
Read the project's actual directory flags so changes cannot silently bypass
this test. Run after the pinned emsdk has been activated in the web CI job.
"""
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
cmake = (root / 'cmake/PerlinCompilerOptions.cmake').read_text(encoding='utf-8')


def web_flags(command):
    matches = re.findall(rf'\b{command}\(([^\n)]*?-fwasm-exceptions[^\n)]*)\)', cmake)
    if len(matches) != 1:
        raise AssertionError(f'Expected one {command} with native Wasm EH')
    flags = shlex.split(matches[0])
    assert '-sSUPPORT_LONGJMP=wasm' in flags, (command, flags)
    return flags


compile_flags = web_flags('add_compile_options')
link_flags = web_flags('add_link_options')
with tempfile.TemporaryDirectory(prefix='perlin-wasm-eh-') as directory:
    work = Path(directory)
    (work / 'no_exceptions.cpp').write_text('''#include <setjmp.h>
extern "C" int tint_style_sjlj() {
    jmp_buf env;
    int value = setjmp(env);
    if (value == 0) longjmp(env, 7);
    return value;
}
''', encoding='utf-8')
    (work / 'host.cpp').write_text('''extern "C" int tint_style_sjlj();
int main() {
    if (tint_style_sjlj() != 7) return 1;
    try { throw 42; } catch (int value) { return value == 42 ? 0 : 2; }
    return 3;
}
''', encoding='utf-8')
    def run(*args):
        subprocess.run(args, cwd=work, check=True)
    run('em++', '-O2', *compile_flags, '-fno-exceptions', '-fno-rtti',
        '-c', 'no_exceptions.cpp', '-o', 'no_exceptions.o')
    run('em++', '-O2', *compile_flags, '-c', 'host.cpp', '-o', 'host.o')
    run('em++', '-O2', *link_flags, '-sENVIRONMENT=node', '-sEXIT_RUNTIME=1',
        'host.o', 'no_exceptions.o', '-o', 'probe.js')
    run('node', 'probe.js')
print('Mixed native Wasm exception and no-exceptions SjLj test passed')
