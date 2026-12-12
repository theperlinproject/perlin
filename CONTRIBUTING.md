# Contributing

## Commits and pull requests

Use Conventional Commits for every commit subject and pull request title. Write `type: description` or `type(scope): description` with a short, imperative description. Use `feat` for features, `fix` for bug fixes, `docs` for documentation, and the type that best describes other changes.

Examples include `fix(singleplayer): skip Microsoft sign-in prompts` and `docs: document the release process`.

## Building

Start at [CMakePresets.json](CMakePresets.json) for the available configurations. The [source layout](docs/source-layout.md) explains the build modules and platform projects. See [platforms](docs/platforms.md) for what each platform ships.

Tests are off by default:

```sh
cmake --preset <preset> -DPERLIN_BUILD_TESTS=ON
cmake --build build/<preset>
ctest --test-dir build/<preset>
```

## Bedrock releases

Use the [Bedrock update guide](docs/bedrock-updates.md) to compare a pinned release, regenerate codecs and verify current and legacy servers.

## Code

See [Source layout](docs/source-layout.md) for the session, renderer and screen boundaries.

- C++23. `.clang-format` is the formatter (clang-format 17 or newer). Keep statements and control flow on separate lines; do not minify hand-written source. Preserve generated tables, bundled data, and third-party sources.
- Format the files you touch with `python tools/format_sources.py <paths>`. Add `--check` to report formatting differences without writing. Paths may be individual C++ files or directories. Avoid unrelated formatting churn in feature changes.
- Protect embedded Emscripten JavaScript (`EM_JS`, `EM_ASM`, and their variants) with `// clang-format off` and `// clang-format on`. Use a multiline body with its closing brace aligned to the macro invocation. `node tests/web_embedded_js_selftest.mjs` checks the actual JavaScript before the web build.
- Shared helpers have one home: string handling is `src/util/Strings.hpp`, paths `src/util/Paths.hpp`, file I/O `src/util/FileIo.hpp`. Before writing a local `Trim`, `Lower` or `StartsWith`, check those and the standard library (`std::string_view::starts_with`, `ends_with` and `contains` cover the prefix and substring cases).
- Avoid legacy Windows SDK macro names (`near`, `far`, `small`, `NEAR`, `FAR`) as C/C++ identifiers. `tools/check_win32_identifiers.py` checks this at configure time on every platform; do not globally undefine SDK macros.
- Comments only where the code cannot say it: non-obvious algorithms, platform requirements, thread-safety and lifetime rules, protocol behavior.
- A change that fixes a bug or adds behaviour comes with a test in `tests/`; register the target in the relevant [test module](cmake/tests/).

## Plugins and the API

Plugin-facing behaviour is defined in [perlin-api](https://github.com/theperlinproject/perlin-api), not here. Change the API there (see its `docs/contributing.md`); change how Perlin implements it in `src/client/systems/mods/` and `src/client/features/mods/`. Perlin-specific host behaviour is documented in `docs/plugin-host.md`.
