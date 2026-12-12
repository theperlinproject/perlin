# Perlin Xbox Dev Mode (UWP)

## Status

The `xbox` job in the Build GitHub Actions workflow attempts to build the actual Perlin game
as a native x64 WindowsStore AppContainer executable and package it as a signed
AppX. The old standalone probe is removed. This is an initial full-game port
implementation, not a verified playable release. A Windows UWP package has
started and initialized D3D12 on Intel UHD Graphics, but a user reported a stuck
Windows splash. Xbox hardware and the startup fix remain unverified. No Store submission, licensed GDK, desktop bridge,
or full-trust process is used. All existing desktop targets keep their own SDL
and renderer configuration.

## Build and sign

Push to main, open a pull request, or manually run Actions > Build. The optional `conduit_ref` input
selects the Conduit source revision; the exact resolved revision is recorded in
build-info.txt. Commit the companion Conduit source to its own repository before
committing Perlin. Conduit owns the native WindowsStore backend, including
CoreWindow swap chains, AppContainer synchronization and memory-budget queries.
The workflow fetches an Xbox-specific SDL3 3.4.18 fork and builds UWP OpenSSL via
vcpkg. Perlin consumes Conduit as an unmodified dependency and checks its public
`CONDUIT_HAS_UWP=1` compile definition. Older Conduit revisions fail at configure
time with an explicit message. Once a known-good revision is verified, pin it.

The workflow builds the normal `Perlin` target, stages its runtime DLLs, checks
that Perlin.exe is x64 and AppContainer-linked, then packs and signs it. Download
`Perlin-xbox-x64.zip` from the `xbox` job or the successful nightly/tag release;
it should contain Perlin-xbox-x64.appx, the Microsoft-signed x64 UWP VCLibs
framework, PerlinXboxDev.cer, and build-info.txt.
A successful package build is not proof of console runtime compatibility.

Local build requires Windows, Visual Studio C++ x64 and UWP tools, Windows SDK
including C++/WinRT, MakeAppx and SignTool, Ninja, Python, Git and bootstrapped
vcpkg (for OpenSSL), Python 3.10 or later and MSYS2 (with `make`, `diffutils`, and optionally NASM in `mingw64/bin`). Set `PERLIN_MSYS2_ROOT` if MSYS2 is not installed in `C:\msys64`. The script builds the pinned, small FFmpeg SDK with the selected WindowsStore MSVC toolchain and caches it in `.ffmpeg-cache/uwp`. From the repository root:

```powershell
.\platforms\xbox\Build-Uwp.ps1 -PackageVersion 1.0.0.1
```

Use `-SdkVersion` to select an installed SDK, `-ConduitRef` for a source revision,
`-ConduitDir` for a separate local Conduit checkout or extracted archive (instead
of cloning), and `-CertificateThumbprint` for a persistent signing certificate. Output is
under `dist/uwp`. `-Unsigned` allows compiling and packaging without signing;
run `Sign-Uwp.ps1` separately before deployment. CI normally creates an ephemeral
self-signed development certificate. For consistent package trust on updates,
configure repository secrets `PERLIN_UWP_PFX_BASE64` and
`PERLIN_UWP_PFX_PASSWORD` for a persistent, private code-signing certificate with
subject `CN=PerlinXboxDev`. These secrets are passed only to the non-pull-request
signing step. Pull request builds use an ephemeral development certificate.
Never distribute the PFX or private key. Increment the package version for each
update; the workflow derives versions from the run number and attempt.

## Sideload

Enable Xbox Dev Mode through Microsoft's activation process. Open Dev Home and
enable Device Portal on a trusted local network. Install the AppX and x64 UWP
VCLibs dependency through its deployment page, following the supported trust
process for the package certificate. Do not expose Device Portal to the internet.
The package certificate is separate from the Device Portal TLS certificate.
Launch Perlin, not a separate probe. Where Dev Home supports selecting the game
classification, use it and restart the title. Installation, classification,
certificate trust and actual graphics feature availability vary by console and
OS. UWP sideloading is distinct from retail Store distribution.

Logs, worlds, downloads, account data and resource packs use the package's
LocalState (ApplicationData.LocalFolder). The package installation directory is
read-only. Device Portal provides supported development access to app data.
The standard Windows updater and desktop URL registrations are not available;
update by installing a newer signed package. External process launching, the desktop FFmpeg executable and desktop Discord integration are disabled on UWP. Replay export uses the statically linked WindowsStore FFmpeg SDK instead. WASM plugins
use the interpreter rather than a native executable-code JIT. The account vault
uses Windows DataProtectionProvider; do not copy desktop DPAPI blobs onto Xbox.

## What must be verified on Windows and Xbox

- A real WindowsStore dependency-backed compile/link, runtime DLL staging,
  package signing and installation. The PE AppContainer bit alone does not
  establish that every imported API is permitted by the Xbox runtime.
- SDL3 fork lifecycle, activation, full-screen presentation, resume, device loss,
  controller hotplug, keyboard and text entry. UWP controller pointer and text
  entry code reuse Perlin's existing input system.
- D3D12 device and CoreWindow swap-chain creation, shader model and resource
  binding compatibility, stock terrain/entity/UI rendering, Java shader packs,
  and GPU memory budget behavior. Conduit has a `uwp` compile job in its existing CI workflow;
  successful compilation still does not guarantee console device compatibility.
- Audio output, authentication (including device/browser flow), TLS, UDP, NetherNet,
  ICE/NetherNet, joining multiplayer servers, storage and world saves, mods and
  suspension/resumption. No authentication or platform restrictions are bypassed.
- Real frame times, 1% lows and memory usage on Xbox One and Series X/S separately.
  The existing quality-preserving optimizations are retained. No game FPS or
  console hardware claims can be made until hardware testing succeeds.

References:
- https://github.com/theperlinproject/SDL3-uwp (Perlin's corrected SDL UWP fork)
- https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/device-portal-xbox
- https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/system-resource-allocation
- https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforcorewindow
- https://learn.microsoft.com/en-us/windows/msix/package/sign-app-package-using-signtool

## Windows startup troubleshooting

If installing both the game and the included VCLibs framework returns
`0x80073D02`, other installed apps may be using that framework. When a
compatible VCLibs framework is already installed, install only the game:

```powershell
Add-AppxPackage -Path ".\Perlin-xbox-x64.appx"
```

For a new package signed by a different development certificate, trust only the
certificate from your own build. Use a higher package version for updates; do
not uninstall the existing app unless you have backed up LocalState.

UWP playback now uses the OS XAudio2 interface on a worker thread, rather than
calling the SDL WinRT WASAPI activation code synchronously on the render thread.
Microphone capture is unchanged and still needs independent UWP testing.
The renderer initializes its WinRT apartment and attempts an early clear-frame
presentation before audio and HUD work. The Windows splash should give way to
a clear frame while the real menu initializes. If it does not, collect the
complete log from:

```powershell
$p = Get-AppxPackage -Name Perlin.Xbox
Get-Content "$env:LOCALAPPDATA\Packages\$($p.PackageFamilyName)\LocalState\perlin.log" -Tail 100
```

The `[uwp]` entries identify window creation, render apartment, startup image
acquisition, Present return, game frame, HUD, and actual game swapchain
presentation. A returned Present call is not itself proof that the compositor
has displayed the image. The `[audio]` entries report native playback startup
or failure. These changes address the suspected first-frame audio deadlock;
Windows and Xbox runtime validation is still required.
