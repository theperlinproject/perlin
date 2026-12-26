<p align="center">
  <img src="resources/branding/perlin_badge.png" width="96" alt="Perlin logo">
</p>
<h1 align="center">Perlin</h1>
<p align="center">An open-source, cross-platform Minecraft-compatible client.</p>
<p align="center">
  <a href="https://github.com/theperlinproject/perlin/releases">Download</a> &nbsp;&middot;&nbsp;
  <a href="https://theperlinproject.github.io/perlin/">Play in browser</a> &nbsp;&middot;&nbsp;
  <a href="https://discord.gg/pVE3qvXaWb">Discord</a> &nbsp;&middot;&nbsp;
  <a href="https://github.com/theperlinproject/perlin/issues">Issues</a>
</p>

## Our mission

Our mission is to make Minecraft and modding accessible to as many people as possible, regardless of the device they play on. We want players to have access to a wide range of features and the freedom to customize their experience without sacrificing performance or compatibility.

Perlin is independently built in C++, with its own renderer, networking, and gameplay systems. We believe creating and using mods should be just as accessible as playing the game itself. By developing Perlin in the open, we want to give players and developers the freedom to create, share, and enjoy new experiences across platforms.

## Features

- Bedrock-compatible multiplayer over NetherNet.
- Singleplayer powered by Perlite.
- Cross-platform hardware-accelerated rendering through Conduit.
- [Distant Terrain](docs/rendering/distant-terrain.md) for landscapes up to 2,048 chunks away, including unexplored terrain in singleplayer.
- Resource packs, shader packs, and server-provided interfaces.
- WebAssembly-based modding through the Perlin API.
- Replay Studio for recording, editing, and exporting gameplay.
- Keyboard and mouse, controller, and touch input.

Perlin is actively developed. Compatibility and feature availability vary across platforms and servers.

## Platforms

Perlin targets Windows, macOS, Linux, FreeBSD, Android, iOS, and the web. Xbox Developer Mode, OpenBSD, and NetBSD are experimental ports.

Download the [stable release](https://github.com/theperlinproject/perlin/releases/latest) or [nightly build](https://github.com/theperlinproject/perlin/releases/tag/nightly), or [play in your browser](https://theperlinproject.github.io/perlin/). The [Perlite server](perlite/README.md) has its own [nightly packages](https://github.com/theperlinproject/perlin/releases/tag/perlite-nightly).

For 64-bit ARM Android phones and tablets, including the Galaxy S21 FE, download [the ARM64 APK (`Perlin.apk`)](https://github.com/theperlinproject/perlin/releases/latest/download/Perlin.apk). The ARM32 and x86_64 APKs are for devices that need those architectures.

## The Perlin Project

Perlin is part of a family of independently developed, open-source projects.

| Project | Description |
| --- | --- |
| [Conduit](https://github.com/theperlinproject/conduit) | Cross-platform graphics and rendering library. |
| [Perlite](perlite/README.md) | Bedrock-compatible server software. Lives in this repository, in `perlite/`. |
| [Perlin API](https://github.com/theperlinproject/perlin-api) | WebAssembly plugin SDK and host runtime. |

See the [source layout](docs/source-layout.md) for a guide to the repository, platform projects and test targets. Read [Contributing](CONTRIBUTING.md) before making changes.

Contributions are welcome. If you encounter a bug or have an idea for Perlin, feel free to [open an issue](https://github.com/theperlinproject/perlin/issues) or submit a pull request.

## Accounts and assets

Microsoft account authentication takes place through Microsoft's authentication services. Perlin does not ask for your Microsoft account password directly and may store authentication tokens locally to keep you signed in. Game resources are obtained separately and remain subject to their respective licenses and terms.

Perlin has no analytics and no advertising. [Privacy](PRIVACY.md) lists what leaves your device and when.

## License

Perlin's source code is available under the [MIT License](LICENSE). Third-party libraries and assets are subject to their respective licenses.

**NOT AN OFFICIAL MINECRAFT PRODUCT. NOT APPROVED BY OR ASSOCIATED WITH MOJANG OR MICROSOFT.**

Minecraft is subject to the [Minecraft EULA](https://www.minecraft.net/eula) and [Usage Guidelines](https://www.minecraft.net/usage-guidelines).
