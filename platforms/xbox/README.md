# Xbox UWP build

The `xbox` job in the Build workflow builds the normal Perlin game target for x64 WindowsStore,
not the previous probe. On a Windows development machine with the UWP C++ tools,
Windows SDK, Ninja, Python, Git and vcpkg installed, run:

```powershell
.\platforms\xbox\Build-Uwp.ps1 -PackageVersion 1.0.0.1
```

The Xbox build requires the updated perlin-api revision-5 host dispatch fix
(`sdk/perlin/host.hpp`). Update that repository before building Perlin. The
package script compiles the SDK's dispatch regression with the WindowsStore
compiler before compiling the game. For an unpublished local SDK checkout,
pass `-ApiDir C:\path\to\perlin-api`.

Use Xbox Dev Mode and Device Portal for development deployment. See
[the full build, signing and deployment notes](../../docs/xbox-dev-mode.md).
The full Windows build and Xbox runtime remain unverified.

## Maintaining an SDL UWP fork

The default Xbox build fetches `theperlinproject/SDL3-uwp` at `uwp-3.4.20`.
The corrected SDL source must be committed to the selected ref. Perlin does
not patch SDL during configuration. The packaging script fetches the ref
freshly, reports its resolved commit, and checks the input contract before
installing dependencies. No GitHub Actions variables are required.

For reproducible builds, set `PERLIN_UWP_SDL_REF` to the full corrected commit
SHA in GitHub Actions repository variables. `PERLIN_UWP_SDL_REPOSITORY` is an
optional override for another corrected fork. `PERLIN_UWP_SDL_PATCHES_IN_FORK`
and `-SdlPatchesInFork` are no longer required. Remove old overrides pointing
at the upstream 3.4.18 tag.

For local development before publishing SDL changes, use the corrected source
checkout (or an extracted source ZIP):

```powershell
.\platforms\xbox\Build-Uwp.ps1 -SdlDir C:\src\SDL3-uwp
```

For direct CMake configuration, `PERLIN_UWP_SDL_SOURCE_DIR` selects a local
checkout; otherwise `PERLIN_UWP_SDL_REPOSITORY` and `PERLIN_UWP_SDL_REF` select
the remote fork. Use a new build directory when switching an old direct-CMake
configuration to the fork, or explicitly set the new repository and revision.
Normal Windows/Android/BSD builds continue using upstream SDL3.

The Xbox renderer defaults to SDR output and one frame in flight. This bounds
render queuing but can reduce throughput compared with multiple frames in
flight; measure frame time and input latency on a console. The framebuffer
extent, capture transitions, and initial presentation policy are logged.

Recommended console checks: move the mouse continuously through more than a
full turn, hold W while moving, click left/right simultaneously, scroll,
open/close the pause menu, enter text in chat, switch controller and mouse,
press Xbox Guide then resume, and compare screenshot colors and UI at each
supported display resolution. Source tests do not certify Xbox timing or
pixel parity; a WindowsStore build and actual console testing are required.
