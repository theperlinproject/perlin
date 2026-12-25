[CmdletBinding()]
param(
    [string]$SdkVersion = '10.0.22621.0',
    [string]$PackageVersion = '1.0.0.0',
    [string]$ConduitRef = 'main',
    [string]$ConduitDir = '',
    [string]$BuildDir = '',
    [string]$OutputDir = '',
    [string]$CertificateThumbprint = '',
    [switch]$Unsigned,
    [string]$ApiDir = '',
    [string]$CompilerLauncher = '',
    [string]$SdlRepo = '',
    [string]$SdlRef = '',
    [switch]$SdlPatchesInFork, # Retained for compatibility; the fork must always be patched.
    [string]$SdlDir = ''
)
$ErrorActionPreference = 'Stop'
# WinRT input fixes are maintained in the SDL fork. Do not modify dependency
# sources during configure, and do not reuse a moving branch from CPM cache.
if (!$SdlRepo) { $SdlRepo = $env:PERLIN_UWP_SDL_REPOSITORY }
if (!$SdlRepo) { $SdlRepo = 'theperlinproject/SDL3-uwp' }
if (!$SdlRef) { $SdlRef = $env:PERLIN_UWP_SDL_REF }
if (!$SdlRef) { $SdlRef = 'uwp-3.4.20' }
if ($SdlRepo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') { throw 'SdlRepo must be GitHub owner/repository.' }
if ($SdlRef -notmatch '^[A-Za-z0-9_./-]+$' -or $SdlRef.StartsWith('-')) { throw 'Invalid SDL revision.' }
Write-Host "SDL UWP: $SdlRepo $SdlRef (fork-provided corrections; no build-time patching)"

$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (!$BuildDir) { $BuildDir = Join-Path $root 'build\uwp' }
if (!$OutputDir) { $OutputDir = Join-Path $root 'dist\uwp' }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
$OutputDir = [IO.Path]::GetFullPath($OutputDir)
if ($PackageVersion -notmatch '^\d+\.\d+\.\d+\.\d+$' -or @($PackageVersion.Split('.') | Where-Object { [long]$_ -gt 65535 }).Count) { throw 'AppX version must contain four components between 0 and 65535.' }
if ($SdkVersion -notmatch '^10\.0\.\d+\.0$') { throw 'Invalid Windows SDK version.' }
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Install Visual Studio C++ x64/UWP build tools.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
$makeappx = Join-Path $kits "bin\$SdkVersion\x64\makeappx.exe"
$sign = Join-Path $kits "bin\$SdkVersion\x64\signtool.exe"
foreach ($p in @($vcvars, $makeappx, $sign, (Join-Path $kits "Include\$SdkVersion\cppwinrt\winrt\base.h"))) {
    if (!(Test-Path -LiteralPath $p)) { throw "Missing UWP build prerequisite: $p" }
}
$vcpkg = $env:VCPKG_INSTALLATION_ROOT
if (!$vcpkg) { $vcpkg = $env:VCPKG_ROOT }
if (!$vcpkg -or !(Test-Path (Join-Path $vcpkg 'vcpkg.exe'))) { throw 'Set VCPKG_ROOT to a bootstrapped vcpkg checkout.' }
$triplet = Join-Path $PSScriptRoot 'triplets'
$deps = Join-Path $BuildDir 'vcpkg-installed'
New-Item -ItemType Directory -Path $BuildDir,$OutputDir -Force | Out-Null
if ($env:GITHUB_ACTIONS -eq 'true' -and $env:VCPKG_BINARY_SOURCES) {
    New-Item -ItemType Directory -Path (Join-Path $root '.vcpkg-binary-uwp') -Force | Out-Null
}
if (!$CompilerLauncher -and (Get-Command sccache -ErrorAction SilentlyContinue)) { $CompilerLauncher = 'sccache' }
$launcherArgs = ''
if ($CompilerLauncher) { $launcherArgs = "-DCMAKE_C_COMPILER_LAUNCHER=`"$CompilerLauncher`" -DCMAKE_CXX_COMPILER_LAUNCHER=`"$CompilerLauncher`"" }
function Check([string]$name) { if ($LASTEXITCODE -ne 0) { throw "$name failed ($LASTEXITCODE)" } }
# Resolve the SDL source first, before expensive dependency builds. The managed
# checkout is separate from CPM so a restored dependency cache cannot select
# the old upstream fork or a stale revision of a moving branch.
if ($SdlDir) {
    $sdlCheckout = (Resolve-Path -LiteralPath $SdlDir).Path
    $sdlRevision = 'local source (revision unavailable)'
    if (Test-Path -LiteralPath (Join-Path $sdlCheckout '.git')) {
        $sdlRevision = (& git -C $sdlCheckout rev-parse HEAD).Trim()
        Check 'Local SDL revision'
        if ((& git -C $sdlCheckout status --porcelain)) { $sdlRevision += ' (working tree modified)' }
    }
} else {
    $sdlCheckout = Join-Path $BuildDir 'sdl-uwp-source'
    if (!(Test-Path -LiteralPath (Join-Path $sdlCheckout '.git'))) {
        New-Item -ItemType Directory -Path $sdlCheckout -Force | Out-Null
        & git -C $sdlCheckout init
        Check 'SDL checkout initialization'
    }
    if ((& git -C $sdlCheckout status --porcelain)) { throw "Managed SDL checkout has local changes: $sdlCheckout. Use -SdlDir for your own checkout." }
    Check 'SDL checkout status'
    & git -C $sdlCheckout fetch --depth=1 "https://github.com/$SdlRepo.git" $SdlRef
    Check 'SDL fork revision fetch'
    & git -C $sdlCheckout checkout --detach FETCH_HEAD
    Check 'SDL fork checkout'
    $sdlRevision = (& git -C $sdlCheckout rev-parse HEAD).Trim()
    Check 'SDL fork revision'
}
if (!(Test-Path -LiteralPath (Join-Path $sdlCheckout 'CMakeLists.txt'))) { throw 'SdlDir is not an SDL source directory.' }
Write-Host "SDL UWP resolved source: $sdlCheckout ($sdlRevision)"
& cmake "-DSDL_SOURCE=$sdlCheckout" -P (Join-Path $root 'tools/uwp/check_sdl.cmake')
Check 'SDL UWP input preflight (push the corrected SDL fork before building)'
# Build dependencies with the WindowsStore ABI, not desktop libraries.
& (Join-Path $vcpkg 'vcpkg.exe') install openssl:x64-perlin-uwp "--overlay-triplets=$triplet" "--x-install-root=$deps" --classic
Check 'UWP OpenSSL installation'
$openssl = Join-Path $deps 'x64-perlin-uwp'
$ffmpegInstall = Join-Path $root '.ffmpeg-cache/uwp'
# Build the same pinned FFmpeg source used by the other library targets,
# using exactly the WindowsStore compiler, SDK and CRT used for Perlin.
$ffmpegBatch = Join-Path $BuildDir 'build-ffmpeg.cmd'
@"
@echo off
call "$vcvars" x64 store $SdkVersion
if errorlevel 1 exit /b 1
python "$root\tools\ci\build_ffmpeg.py" --target uwp --arch x64 --cache "$ffmpegInstall"
if errorlevel 1 exit /b 1
"@ | Set-Content -LiteralPath $ffmpegBatch -Encoding ASCII
& cmd.exe /d /c "`"$ffmpegBatch`""
Check 'UWP FFmpeg installation'
$ffmpeg = Join-Path $ffmpegInstall 'x64-perlin-uwp'

# Use Conduit as a normal, unmodified dependency. A local source archive or
# checkout can be selected explicitly; otherwise fetch the requested revision.
if ($ConduitDir) {
    $checkout = (Resolve-Path -LiteralPath $ConduitDir).Path
    if (!(Test-Path -LiteralPath (Join-Path $checkout 'CMakeLists.txt'))) { throw 'ConduitDir is not a Conduit source directory.' }
    $revision = 'local source (revision unavailable)'
    if (Test-Path -LiteralPath (Join-Path $checkout '.git')) {
        $revision = (& git -C $checkout rev-parse HEAD).Trim()
        Check 'Local Conduit revision'
        if ((& git -C $checkout status --porcelain)) { $revision += ' (working tree modified)' }
    }
} else {
    $checkout = Join-Path $BuildDir 'conduit-source'
    if (!(Test-Path (Join-Path $checkout '.git'))) {
        & git clone --no-checkout https://github.com/theperlinproject/conduit.git $checkout
        Check 'Conduit clone'
    } else {
        & git -C $checkout fetch --prune origin
        Check 'Conduit fetch'
    }
    # Fetch the requested ref (branch, tag or commit) and resolve the freshly fetched object.
    & git -C $checkout fetch origin $ConduitRef
    Check 'Conduit ref fetch' 
    & git -C $checkout checkout --detach FETCH_HEAD
    Check 'Conduit checkout'
    $revision = (& git -C $checkout rev-parse HEAD).Trim()
    Check 'Conduit revision'
}
$commit = (& git -C $root rev-parse HEAD 2>$null)
if ($LASTEXITCODE -ne 0) { $commit = '' }
# vcvarsall's store argument selects the AppContainer toolchain and libraries.
# Keep the host shader tools on the build machine. Ninja avoids MSBuild's
# per-executable default manifest/package generation.
$apiSource = ''
if ($ApiDir) {
    $apiSource = (Resolve-Path -LiteralPath $ApiDir).Path
    if (!(Test-Path -LiteralPath (Join-Path $apiSource 'cmake/PerlinApi.cmake'))) { throw 'ApiDir is not a perlin-api source directory.' }
}
$bin = Join-Path $BuildDir 'game'
# Whole-program optimisation takes 22 minutes to link, so nightlies go without it.
$ltoArgs = if ($env:PERLIN_UPDATE_CHANNEL -eq 'nightly') { '-DPERLIN_LTO=OFF' } else { '' }
$updateArgs = ($env:PERLIN_UPDATE_FLAGS -split ' ' |
    Where-Object { $_ -match '^-DPERLIN_(UPDATE_[A-Z_]+|BUNDLE_VERSION)=' }) -join ' '
$batch = Join-Path $BuildDir 'build-game.cmd'
@"
@echo off
call "$vcvars" x64 store $SdkVersion
if errorlevel 1 exit /b 1
cmake -S "$root" -B "$bin" -G Ninja -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=$SdkVersion -DCMAKE_SYSTEM_PROCESSOR=AMD64 -DCMAKE_BUILD_TYPE=Release -DPERLIN_USE_CLANG_CL=OFF -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DPERLIN_BUILD_TESTS=OFF -DPERLIN_CONDUIT_DIR="$checkout" -DPERLIN_API_SOURCE_DIR="$apiSource" -DOPENSSL_ROOT_DIR="$openssl" -DFFMPEG_ROOT="$ffmpeg" -DPERLIN_REQUIRE_FFMPEG=ON -DPERLIN_BUILD_COMMIT="$commit" -DPERLIN_COMPILER_CACHE=OFF -DPERLIN_UWP_SDL_REPOSITORY="$SdlRepo" -DPERLIN_UWP_SDL_REF="$SdlRef" -DPERLIN_UWP_SDL_SOURCE_DIR="$sdlCheckout" -DPERLIN_UWP_SDL_APPLY_PATCHES=OFF $ltoArgs $launcherArgs $updateArgs
if errorlevel 1 exit /b 1
echo Checking shared plugin host adapter with the Xbox compiler...
cmake --build "$bin" --target perlin_uwp_api_check
if errorlevel 1 exit /b 1
cmake --build "$bin" --target perlin_uwp_stage --parallel 4
if errorlevel 1 exit /b 1
"@ | Set-Content -LiteralPath $batch -Encoding ASCII
& cmd.exe /d /c "`"$batch`""
Check 'Full Perlin WindowsStore build'
$stage = Join-Path $bin 'uwp-stage'
$exe = Join-Path $stage 'Perlin.exe'
function Assert-AppContainerX64([string]$path) {
    $bytes = [IO.File]::ReadAllBytes($path)
    if ($bytes.Length -lt 256 -or [BitConverter]::ToUInt16($bytes,0) -ne 0x5a4d) { throw "Invalid PE: $path" }
    $pe = [BitConverter]::ToInt32($bytes,60)
    if ($pe -lt 0 -or $pe -gt $bytes.Length-96 -or [BitConverter]::ToUInt32($bytes,$pe) -ne 0x4550 -or [BitConverter]::ToUInt16($bytes,$pe+4) -ne 0x8664 -or [BitConverter]::ToUInt16($bytes,$pe+24) -ne 0x20b) { throw "Not an x64 PE32+ executable: $path" }
    if (([BitConverter]::ToUInt16($bytes,$pe+24+70) -band 0x1000) -eq 0) { throw "Not AppContainer-linked: $path" }
}
Assert-AppContainerX64 $exe
if (!(Test-Path (Join-Path $stage 'SDL3.dll'))) { throw 'SDL3 UWP runtime was not staged.' }
[xml]$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'Package.appxmanifest') -Raw
$manifest.Package.Identity.Version = $PackageVersion
$manifest.Package.Identity.ProcessorArchitecture = 'x64'
$manifest.Save((Join-Path $stage 'AppxManifest.xml'))
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Assets') -Destination $stage -Recurse -Force
& cmake -E copy_directory (Join-Path $ffmpeg 'licenses') (Join-Path $stage 'ffmpeg-licenses')
Check 'FFmpeg license staging'
# Include the Microsoft-signed UWP runtime package, never a desktop CRT package.
$roots = @((Join-Path ${env:ProgramFiles(x86)} 'Microsoft SDKs\Windows Kits\10\ExtensionSDKs\Microsoft.VCLibs'), (Join-Path $vs 'VC\Redist\MSVC'))
$roots = @($roots | Where-Object { Test-Path $_ })
if (!$roots.Count) { throw 'No UWP VCLibs SDK directories found.' }
$framework = Get-ChildItem -LiteralPath $roots -Recurse -File -Filter 'Microsoft.VCLibs.x64.14.00.appx' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -notmatch '(?i)\\Debug\\|Desktop' } | Sort-Object FullName -Descending | Select-Object -First 1
if (!$framework) { throw 'Microsoft.VCLibs.140.00 x64 Release UWP framework not found. Install the VS C++ UWP tools and VCLibs SDK.' }
$appx = Join-Path $OutputDir 'Perlin-xbox-x64.appx'
# Remove a stale artifact before packaging; a failed build cannot upload an old package.
Remove-Item -LiteralPath $appx -Force -ErrorAction SilentlyContinue
& $makeappx pack /d $stage /p $appx /o
Check 'MakeAppx'
Copy-Item -LiteralPath $framework.FullName -Destination (Join-Path $OutputDir $framework.Name) -Force
@("Perlin commit: $commit", "Conduit commit: $revision", "SDL3: $SdlRepo $SdlRef (Perlin source corrections: $sdlApply)", "SDK: $SdkVersion", "Package: $PackageVersion", "Initial package unsigned: true") | Set-Content (Join-Path $OutputDir 'build-info.txt')
if (!$Unsigned) {
    & (Join-Path $PSScriptRoot 'Sign-Uwp.ps1') -SdkVersion $SdkVersion -OutputDir $OutputDir -CertificateThumbprint $CertificateThumbprint
} else { Write-Warning 'Unsigned package is not installable until signed.' }
Write-Host "Package output: $OutputDir"
