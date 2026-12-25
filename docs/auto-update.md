# Nightly builds and auto update

## Publishing

The root `VERSION` file contains the public version in `MAJOR.MINOR.PATCH` form.
To publish a stable release, change that one value on `main` (for example from
`0.1.0` to `0.1.1`), commit and push. The Build workflow creates the matching
`v0.1.1` tag and GitHub release. An unchanged value skips stable publication. A lower
version or an existing tag fails the publication check.

Every push to `main` builds a nightly of its last commit, so platform checks
appear in the commit summary. A newer push replaces a build that is still
running. To build another commit of `main`, start the Build workflow by hand
with its full SHA. It joins the nightly history and cannot replace the rolling
nightly. A version bump also produces a separate stable build. The two builds
follow their own update channels.
The rolling [nightly prerelease](https://github.com/theperlinproject/perlin/releases/tag/nightly)
contains the latest published packages. Release notes list any missing platforms.
Pull requests and manual builds without a nightly revision do not publish.

The workflow run number keeps installer upgrades ordered across channels and the
public version reset. Keep the existing Build workflow and Android signing key.

## Choosing a channel

Stable installations check stable releases. To try the latest nightly, open
**Options → Perlin Settings → App → Download latest nightly**. The download
works with Auto Update off. Return to the title screen to confirm installation.
Closing a stable client without confirming leaves it on stable. Installed
nightlies follow the nightly channel. Choose **Return to stable** to switch back.
**Nightly history** shows compatible packages from the ten most recent archived
nightlies. The list fills as new builds publish. A missing platform is skipped.
Xbox packages join their original build when available.

Writable desktop ZIP installations and AppImages keep one previous installation
after an in-game update. Choose **Restore previous** and confirm on the title
screen. After three consecutive launches that fail before renderer startup,
the next interactive launch offers recovery before loading the renderer.
A rollback skips automatic updates through the build you rolled back from
on clients with this feature. Turn off Auto Update to stay on an older build.

Restoring the application does not restore world saves, packs, accounts or
preferences. Back up worlds before opening them with an older client.
For installer-managed versions, Perlin offers older packages for manual
download. The OS may prevent downgrades, especially on Android and iOS.
Perlin never uninstalls the app to force a downgrade.

Published builds carry their commit, build sequence and repository. The native
updater matches the package format and architecture and verifies the download
against the release SHA-256 manifest. The web client opens the nightly release page.

| Download | Update behavior |
|---|---|
| Windows MSI | Downloads the matching MSI. **Install update** opens Windows Installer, requests administrator approval, and closes Perlin so Windows can replace it. |
| Windows Setup EXE | Downloads the matching Setup EXE and opens its upgrade wizard. |
| Windows portable and plain ZIPs, Linux ZIP, FreeBSD ZIP | Stages an in-place update and offers a restart. Portable settings and worlds stay in the data directory. |
| macOS ZIP or DMG | An app copied from either download updates in place from the matching ZIP. A read-only disk image offers the release download. |
| Linux AppImage | Downloads the matching AppImage and replaces it on restart. |
| Debian package | Downloads the matching DEB and opens it in the desktop package installer. |
| Flatpak bundle | Downloads the new bundle and opens it through the desktop's file-opening portal. A software center that handles Flatpak bundles can install it. |
| OpenBSD and NetBSD ZIPs | Updates in place when the archive matches the running OS release and machine architecture. |
| Android APKs | Downloads the matching ABI and opens the Android package installer. |
| iOS IPA | Detects new releases. AltStore or SideStore installs updates through the source feed for the chosen channel. |
| Xbox Dev Mode AppX | Detects new signed bundles. Install the update through Xbox Device Portal. |
| Web ZIP and GitHub Pages | Offers a fresh reload after the host deploys a new build. Self-hosted sites deploy their own ZIP updates. |

Older MSI, DEB, and Flatpak builds that disabled update checking need one
manual upgrade to a build with this updater. MSI upgrades preserve the Windows
Installer registration and the player's data. If a Linux desktop cannot open
its installer, download the matching package from the release and use
`sudo apt install ./Perlin-linux-x64.deb` (or its arm64 equivalent) or
`flatpak install --reinstall ./Perlin.flatpak` in the same Flatpak installation
scope as the original app.

Options → Perlin Settings → **Auto Update** turns off checks, as does
`PERLIN_NO_UPDATE=1`. Local development builds have no release feed.

## Repository secrets

| Secret | Why |
|--------|-----|
| `ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASSWORD` | Required for published Android APKs. Reuse the same private signing key for all builds and ABIs. |
| `MACOS_CERTIFICATE_P12` (base64), `MACOS_CERTIFICATE_PASSWORD`, `MACOS_SIGNING_IDENTITY` | Developer ID signing. |
| `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD` | Notarization: with it a downloaded Perlin opens with no Gatekeeper warning at all. |

Without the Apple secrets the app is ad-hoc signed: macOS opens it after **System Settings → Privacy & Security →
Open Anyway** (or `xattr -cr Perlin.app`). It no longer reports the app as damaged. Updates installed by the game
itself are never quarantined, so the warning only ever appears for the first download.

## Android: one-time release signing setup

Android identifies Perlin by the application ID `io.perlin.client` and its signing
certificate. The Build workflow uses the same application ID and GitHub Actions
run number as `versionCode` for every Android ABI. Android accepts updates when
the certificate matches and the version code is not lower than the installed one.
The normal system installer updates the app without removing its private storage,
including settings, worlds, resource packs, mods and sign-in data.

**Reuse the existing release keystore if one exists.** Do not generate another
one just because a new version is being built. If no permanent key exists, create
one once on a trusted computer with a JDK installed:

```sh
keytool -genkeypair -keystore perlin-release.jks -storetype JKS -alias perlin -keyalg RSA -keysize 3072 -validity 10000
```

Keep the keystore and its passwords backed up securely, outside the repository.
If you have an existing keystore, use its actual alias and passwords in the
following steps instead. From the repository's **Settings > Secrets and variables
> Actions**, add these four repository secrets:

| Secret | Value |
|--------|-------|
| `ANDROID_KEYSTORE_BASE64` | Base64 contents of the permanent keystore file |
| `ANDROID_KEYSTORE_PASSWORD` | Keystore password |
| `ANDROID_KEY_ALIAS` | Alias of the private signing key (e.g. `perlin`) |
| `ANDROID_KEY_PASSWORD` | Private key password |

To supply the base64 value with the GitHub CLI, from a trusted local checkout:

```sh
base64 < perlin-release.jks | tr -d '\r\n' | gh secret set ANDROID_KEYSTORE_BASE64
```

On Windows PowerShell the equivalent is:

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes((Resolve-Path .\perlin-release.jks).Path)) | gh secret set ANDROID_KEYSTORE_BASE64
```

Then obtain the **SHA-256 certificate fingerprint** (not the hash of the keystore
file):

```sh
keytool -list -v -keystore perlin-release.jks -alias perlin
```

Under **Actions > Variables**, create the repository variable
`ANDROID_SIGNING_CERT_SHA256` with the value from `SHA256:`. Colons and uppercase
hexadecimal are accepted. This fingerprint is public, but the private key and
passwords must remain secret. Record the fingerprint once; do not change it on
ordinary releases.

CI refuses to publish when any signing input is missing or the key's fingerprint
changes. After building, it checks the actual APK's signature, package ID and
version code before uploading it. Every published ABI must pass. Nonpublishing
pull requests and local development builds can explicitly use
`-PallowDebugReleaseSigning=true` with `assembleRelease`; those APKs are not
interchangeable with official builds. `assembleDebug` still works without release
secrets. To build an update-compatible release locally, supply all four
`PERLIN_KEYSTORE`, `PERLIN_KEYSTORE_PASSWORD`, `PERLIN_KEY_ALIAS` and
`PERLIN_KEY_PASSWORD` environment variables and a nondecreasing
`-PappVersionCode=<number>`.

### Existing installations

To check a previously installed build, run
`apksigner verify --print-certs old.apk` (on Windows use `apksigner.bat` from the
Android SDK build-tools) and compare its certificate SHA-256 digest with the
pinned fingerprint. If the original private key is still available, use it for
release signing. If the old APK was signed with a disposable CI debug key that
has been lost, Android cannot accept a differently signed APK as its update.
There is no manifest or installer flag that can override this. Do not uninstall
before backing up accessible data: uninstalling can erase private Perlin files,
and a newly signed app cannot recover another signing identity's private data.
Once installed with the permanent key, subsequent releases update in place.

Device verification after configuring signing: install one official APK, create a
world or change a setting, then install the next official APK for the same ABI
with `adb install -r path/to/Perlin.apk` or the Android package installer. Verify
that the version advanced and the world and settings are still present. Use
`adb shell dumpsys package io.perlin.client` to inspect the installed version.
