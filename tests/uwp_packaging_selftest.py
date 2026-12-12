#!/usr/bin/env python3
"""Check package layout and exercise the real Perlin CMake dependency contract.

The CMake fixtures test dependency selection and error reporting only; they are
not a simulation of DirectX or a substitute for a WindowsStore build.
"""
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

root = Path(__file__).resolve().parents[1]
ns = {'p': 'http://schemas.microsoft.com/appx/manifest/foundation/windows10',
      'uap': 'http://schemas.microsoft.com/appx/manifest/uap/windows10'}
manifest = ET.parse(root / 'platforms/xbox/Package.appxmanifest').getroot()
assert manifest.find('p:Identity', ns).attrib['ProcessorArchitecture'] == 'x64'
assert manifest.find('p:Identity', ns).attrib['Publisher'] == 'CN=PerlinXboxDev'
app = manifest.find('p:Applications/p:Application', ns)
assert app.attrib['Executable'] == 'Perlin.exe' and app.attrib['EntryPoint'] == 'Perlin.App'
for key in ('Square150x150Logo', 'Square44x44Logo'):
    path = app.find('uap:VisualElements', ns).attrib[key].replace('\\', '/')
    assert (root / 'platforms/xbox' / path).is_file()
assert (root / 'platforms/xbox/Assets/StoreLogo.png').is_file()
assert 'runFullTrust' not in ET.tostring(manifest, encoding='unicode')
assert not (root / 'platforms/xbox/Probe.cpp').exists()
assert not (root / '.github/workflows/xbox-probe.yml').exists()
assert not (root / '.github/workflows/uwp.yml').exists()
workflow = (root / '.github/workflows/build.yml').read_text()
assert workflow.startswith('name: Build\n')
assert '\n  xbox:\n    name: xbox\n' in workflow
uwp_job = workflow.split('\n  xbox:\n', 1)[1].split('\n  pages:\n', 1)[0]
assert 'Build-Uwp.ps1' in uwp_job and 'Sign-Uwp.ps1' in uwp_job
assert 'PERLIN_UWP_PFX_BASE64' not in uwp_job.split('name: Sign Xbox sideload package')[0]
assert "if: github.event_name != 'pull_request'" in uwp_job
assert 'Sign pull request package with development certificate' in uwp_job
assert 'dist/Perlin-xbox-x64.zip' in uwp_job and 'archive: false' in uwp_job
assert 'needs: [native, windows-arm64, freebsd, openbsd, netbsd, flatpak, web, android, ios, xbox]' in workflow
assert 'perlin_uwp_stage' in (root / 'platforms/xbox/Build-Uwp.ps1').read_text()
assert 'add_executable(Perlin WIN32 ${PERLIN_SOURCES}' in (root / 'cmake/PerlinApplication.cmake').read_text()
assert not (root / 'tools/uwp/prepare_conduit.py').exists()
script = (root / 'platforms/xbox/Build-Uwp.ps1').read_text()
assert 'prepare_conduit' not in script and '.perlin-uwp-prepared' not in script
assert 'git apply' not in script and 'git patch' not in script
assert '$ConduitDir' in script and '-DPERLIN_CONDUIT_DIR' in script
# Both direct CMake and CI must default to the corrected fork; an older
# cached dependency must not trigger another source rewrite.
dependencies = (root / 'cmake/PerlinDependencies.cmake').read_text()
for token in ('theperlinproject/SDL3-uwp', 'uwp-3.4.20'):
    assert token in dependencies and token in script and token in uwp_job
assert 'perlin_patch_uwp_pointer_input' not in dependencies
assert 'perlin_require_uwp_sdl_input("${SDL3_SOURCE_DIR}")' in dependencies
assert 'CPMAddPackage(NAME SDL3 SOURCE_DIR' in dependencies
assert '$SdlDir' in script and 'sdl-uwp-source' in script
assert 'fetch --depth=1 "https://github.com/$SdlRepo.git" $SdlRef' in script
assert 'checkout --detach FETCH_HEAD' in script
assert 'SDL UWP resolved source:' in script
assert '-DPERLIN_UWP_SDL_SOURCE_DIR="$sdlCheckout"' in script
assert '-DPERLIN_UWP_SDL_APPLY_PATCHES=OFF' in script
assert script.index('tools/uwp/check_sdl.cmake') < script.index('install openssl:x64-perlin-uwp')
assert 'uwp-x64-fork-v2-' in uwp_job
assert not (root / 'cmake/PerlinUwpPointer.cmake').exists()
assert not (root / 'tools/uwp/patch_sdl.cmake').exists()
assert 'CPMAddPackage(NAME SDL3 GITHUB_REPOSITORY libsdl-org/SDL GIT_TAG release-3.4.18)' in dependencies
print('UWP SDL fork defaults, fresh revision checkout, read-only preflight, isolated desktop SDL: passed')
integration = (root / 'cmake/PerlinConduit.cmake').read_text()
assert 'CONDUIT_HAS_UWP=1' in integration and '.perlin-uwp-prepared' not in integration
assert 'target_link_libraries(conduit' not in integration
print('UWP manifest, assets, real game target, native dependency, workflow, signing separation: passed')



def check_contract(base, name, native, uwp, preexisting=False):
    src = base / name
    src.mkdir()
    dep = src / 'conduit'
    dep.mkdir()
    implementation = 'add_library(conduit INTERFACE)\nadd_library(conduit::conduit ALIAS conduit)\n'
    if native:
        implementation += 'target_compile_definitions(conduit INTERFACE CONDUIT_HAS_UWP=1)\n'
    source_file = dep / 'CMakeLists.txt'
    source_file.write_text(implementation)
    wrapper = (root / 'cmake/PerlinConduit.cmake').as_posix()
    contents = 'cmake_minimum_required(VERSION 3.28)\nproject(contract LANGUAGES NONE)\n'
    if preexisting:
        contents += 'add_subdirectory(conduit)\n'
    contents += f'set(PERLIN_UWP {"ON" if uwp else "OFF"})\n'
    contents += f'set(PERLIN_CONDUIT_DIR "{dep.as_posix()}" CACHE PATH "")\n'
    contents += f'include("{wrapper}")\n'
    (src / 'CMakeLists.txt').write_text(contents)
    result = subprocess.run(['cmake', '-S', str(src), '-B', str(src / 'build')],
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    expected = native or not uwp
    assert (result.returncode == 0) == expected, result.stdout
    if not expected:
        assert 'Xbox requires Conduit with native WindowsStore support' in result.stdout, result.stdout
    assert source_file.read_text() == implementation

with tempfile.TemporaryDirectory(prefix='perlin-uwp-contract-') as temp:
    base = Path(temp)
    for preexisting in (False, True):
        for native in (False, True):
            for uwp in (False, True):
                check_contract(base, f'{preexisting}-{native}-{uwp}', native, uwp, preexisting)
print('8 actual CMake dependency-contract cases: passed; source checkout unchanged')

# Check that the AppContainer compatibility include belongs only to LevelDB.
# A real Windows SDK compile is still required to validate the API imports.
protocol_match = re.search(r'set\(PERLIN_PROTOCOL_VERSION (\d+)\)', (root / 'cmake/PerlinProtocol.cmake').read_text())
assert protocol_match, 'PERLIN_PROTOCOL_VERSION not found'
protocol_version = protocol_match.group(1)
with tempfile.TemporaryDirectory(prefix='perlin-leveldb-contract-') as temp:
    base = Path(temp)
    for xbox in (False, True):
        src = base / ('xbox' if xbox else 'desktop')
        src.mkdir()
        dep = src / 'perlite'
        dep.mkdir()
        # Interface libraries also accept target_compile_options with INTERFACE,
        # but the production wrapper uses PRIVATE, so configure a real static target.
        # LANGUAGES NONE avoids requiring a configured MSVC shell for this fixture.
        dep_code = ('add_library(leveldb STATIC dummy.cpp)\n'
                    'set_target_properties(leveldb PROPERTIES LINKER_LANGUAGE CXX)\n'
                    'target_link_libraries(leveldb original_dependency)\n'
                    'add_library(other_dependency STATIC dummy.cpp)\n'
                    'set_target_properties(other_dependency PROPERTIES LINKER_LANGUAGE CXX)\n')
        (dep / 'CMakeLists.txt').write_text(dep_code)
        (dep / 'dummy.cpp').write_text('int dummy() { return 0; }\n')
        (dep / 'include/perlite').mkdir(parents=True)
        (dep / 'include/perlite/perlite.h').write_text(
            '#define PERLITE_NATIVE_GAMEPLAY_AND_HOST_PLUGINS 1\n'
            '#define PERLITE_HAS_EMBEDDED_PAUSE 1\n')
        # PerlinPerlite.cmake also reads the embedded server's login protocol and
        # checks that Perlin has a codec for it, so give the fixture the current one.
        (dep / 'src/network/session').mkdir(parents=True)
        (dep / 'src/network/session/SessionInternal.hpp').write_text(
            f'inline constexpr int kProtocol = {protocol_version};\n'
            'inline constexpr const char* kGameVersion = "1.26.70";\n')
        # Stop before generation after exercising the actual target commands and
        # verifying properties; no compiler is needed for configure-only assertions.
        code = ('cmake_minimum_required(VERSION 3.28)\nproject(leveldb_contract LANGUAGES NONE)\n'
                f'set(PERLIN_UWP {"ON" if xbox else "OFF"})\n'
                f'set(PERLIN_PROTOCOL_VERSION {protocol_version})\n'
                f'set(PERLITE_SOURCE_DIR "{dep.as_posix()}" CACHE PATH "")\n'
                f'include("{(root / "cmake/PerlinPerlite.cmake").as_posix()}")\n'
                'get_target_property(opts leveldb COMPILE_OPTIONS)\n'
                'get_target_property(libs leveldb LINK_LIBRARIES)\n'
                'get_target_property(other_opts other_dependency COMPILE_OPTIONS)\n'
                'if(other_opts MATCHES "LevelDbAppFileApi")\nmessage(FATAL_ERROR "leaked include")\nendif()\n'
                'if(PERLIN_UWP)\n'
                'if(NOT opts MATCHES "LevelDbAppFileApi.hpp" OR NOT libs MATCHES "windowsapp")\n'
                'message(FATAL_ERROR "missing app API mapping")\nendif()\nelse()\n'
                'if(opts MATCHES "LevelDbAppFileApi" OR libs MATCHES "windowsapp")\n'
                'message(FATAL_ERROR "desktop unexpectedly altered")\nendif()\nendif()\n'
                'message(FATAL_ERROR "LEVELDB_CONTRACT_OK")\n')
        (src / 'CMakeLists.txt').write_text(code)
        result = subprocess.run(['cmake', '-S', str(src), '-B', str(src / 'build')],
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        assert 'LEVELDB_CONTRACT_OK' in result.stdout, result.stdout
        assert (dep / 'CMakeLists.txt').read_text() == dep_code
print('LevelDB target scoping and link-signature contracts (desktop + Xbox): passed')

# The shared API fix must be present before a long Xbox build starts. The
# actual compiler check is a separate object target, built before the game.
assert 'include(cmake/PerlinUwpApiCheck.cmake)' in (root / 'CMakeLists.txt').read_text()
assert script.index('--target perlin_uwp_api_check') < script.index('--target perlin_uwp_stage')
assert '-DPERLIN_API_SOURCE_DIR="$apiSource"' in script
assert '$ApiDir' in script
with tempfile.TemporaryDirectory(prefix='perlin-uwp-api-') as temp:
    base = Path(temp)
    for updated in (False, True):
        src = base / str(updated)
        sdk = src / 'sdk checkout'
        (sdk / 'tests').mkdir(parents=True)
        if updated:
            (sdk / 'tests/host_dispatch_test.cpp').write_text('int main() { return 0; }\n')
        (src / 'CMakeLists.txt').write_text(
            'cmake_minimum_required(VERSION 3.28)\nproject(api_contract LANGUAGES NONE)\n'
            'add_library(perlin_api INTERFACE)\nadd_library(perlin::api ALIAS perlin_api)\n'
            f'set(PERLIN_API_DIR "{sdk.as_posix()}")\n'
            f'include("{(root / "cmake/PerlinUwpApiCheck.cmake").as_posix()}")\n'
            'get_target_property(kind perlin_uwp_api_check TYPE)\n'
            'get_target_property(libs perlin_uwp_api_check LINK_LIBRARIES)\n'
            'if(NOT kind STREQUAL "OBJECT_LIBRARY" OR NOT libs STREQUAL "perlin::api")\n'
            'message(FATAL_ERROR "wrong API preflight target")\nendif()\n'
            'message(FATAL_ERROR "API_PREFLIGHT_CONTRACT_OK")\n')
        result = subprocess.run(['cmake', '-S', str(src), '-B', str(src / 'build')],
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        expected = ('API_PREFLIGHT_CONTRACT_OK' if updated else
                    'Xbox requires the updated perlin-api host dispatch fix')
        assert expected in result.stdout, result.stdout
print('Xbox API preflight: updated SDK accepted, stale SDK rejected; compile target correctly scoped')

# Startup path contracts (these are not runtime/driver tests).
audio = (root / 'src/client/systems/audio/AudioEngine.cpp').read_text()
open_body = audio.split('bool AudioEngine::Open(', 1)[1].split('void AudioEngine::RunNativePlayback', 1)[0]
header = (root / 'src/client/systems/audio/AudioEngine.hpp').read_text()
assert 'std::thread nativePlayback;' in header
assert 'std::atomic<bool> nativeStopRequested{false};' in header
assert open_body.index('Close();') < open_body.index('nativeStopRequested.store(false);')
assert open_body.index('nativeStopRequested.store(false);') < open_body.index('nativePlayback = std::thread')
assert open_body.index('nativePlayback = std::thread') < open_body.index('#else') < open_body.index('SDL_InitSubSystem')
worker = audio.split('void AudioEngine::RunNativePlayback()', 1)[1].split('void AudioEngine::Close()', 1)[0]
assert worker.index('nativeStopRequested.load()') < worker.index('RoInitialize(RO_INIT_MULTITHREADED)')
assert 'CreateMasteringVoice' in worker and 'CreateSourceVoice' in worker
assert 'while (!nativeStopRequested.load())' in worker
assert '!nativeStopRequested.load() &&' in worker
assert 'ring.CanWrite(state.BuffersQueued)' in worker
close_body = audio.split('void AudioEngine::Close()', 1)[1].split('void AudioEngine::Callback', 1)[0]
assert close_body.index('nativeStopRequested.store(true);') < close_body.index('nativePlayback.joinable()')
assert close_body.index('nativePlayback.joinable()') < close_body.index('nativePlayback.join();')
assert close_body.index('nativePlayback.join();') < close_body.index('std::lock_guard lock(mutex)')
# Exercise the same repository-wide portability gate used by CMake, including
# the UWP-only code paths that are not compiled on Linux or desktop Windows.
subprocess.run([sys.executable, str(root / 'tools/check_portability.py'), str(root)], check=True)
rhi = (root / 'src/client/systems/renderer/gpu/RenderContext_rhi.cpp').read_text()
init = rhi.split('bool RenderContext_rhi::Initialize(', 1)[1].split('bool RenderContext_rhi::StartDevice(', 1)[0]
assert 'PresentClearImage(*list, image)' in init and 'gpu.EndFrame();' in init
frame = (root / 'src/client/application/PerlinFrame.cpp').read_text()
assert frame.index('RoInitialize(RO_INIT_MULTITHREADED)') < frame.index('renderer->Initialize(*platform, options)')
assert 'first game frame: HUD initialization' in frame
presentation = (root / 'src/client/systems/renderer/gpu/passes/Frame.cpp').read_text()
assert 'first game swapchain Present returned' in presentation
assert 'iphlpapi winhttp xaudio2)' in (root / 'cmake/PerlinLink.cmake').read_text()
print('UWP startup, native playback and first-present source contracts: passed')
