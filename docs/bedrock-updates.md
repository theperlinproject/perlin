# Updating Bedrock support

Perlin's app updater installs Perlin builds. The `bedrock-data` workflow tracks Minecraft releases and opens a draft for the maintainer. A protocol update ships once its codecs and game behavior have been verified and a Perlin build has been released.

## Prepare a release

Run this from a clean branch based on `main` with Python 3.11 or newer and the authenticated GitHub CLI. Replace the tag with the exact `bedrock-data` release you want to prepare.

```sh
python3 -B tools/bedrock_update.py --release v1.26.70 --report /tmp/bedrock-update.md
```

The tool verifies `protocol.json` and both block files against the release manifest. It also checks that the palette deltas cover every supported legacy protocol. It compares the packet registry and wire types with the matching release for the current checkout. The report lists changed fields, affected packet types, and the Perlin source sites the packet audit can identify. Use `--data DIR --baseline DIR` to work from previously downloaded release files.

| Status | Maintainer action |
| --- | --- |
| `unchanged` | No release work is required. |
| `ready` | Rerun with `--write` to update the worktree and run verification. |
| `review` | Review the wire diff and the listed handlers before applying the release. |

A changed wire format needs a reviewed ProtoDef spec based on the current file in `tools/protogen/specs`. Translate the changed packet definitions, adjust `overrides.json` when the packet uses a custom codec, and update the affected handlers if the wire or behavior requires it. Confirm ambiguous changes against the corresponding official executable or packet evidence. A wire change under the same protocol number requires separate investigation because that number selects the codec for both versions.

```sh
python3 -B tools/bedrock_update.py --release "$bedrock_release_tag" \
  --spec /tmp/bedrock-reviewed.json --write --report /tmp/bedrock-update.md
```

`--write` applies validated changes to the worktree. `--codec-output DIR` keeps the generated C++ for inspection. When the protocol number changes, the previous spec becomes a legacy spec and gets its own generated codec and bridge. The single NetherNet retry after an empty discovery response uses that previous version. Releases with identical upstream wire schemas can reuse the previous spec. Session code with a version-specific handshake or fallback still needs a review when the protocol changes.

The scheduled workflow also catches wire-only releases with identical block files. Each run publishes the comparison as an artifact. Its draft branch contains the report when a port is needed and the prepared source changes when generation succeeds. Existing branches stay available for the maintainer's edits. A draft created by the workflow token may need a maintainer push to start the normal PR workflows.

## Verify the update

Keep at least two entries in [the pinned BDS matrix](../tools/bedrock-smoke.json). Include the new protocol and a configured legacy protocol with a dedicated server that supports NetherNet. Pin the four-part BDS version and SHA-256 of each platform's official archive. The smoke script checks those values before running the server. [Minecraft Bedrock Dedicated Server downloads](https://www.minecraft.net/en-us/download/server/bedrock)

Build Perlin once with `PERLIN_BUILD_TESTS=ON`, or reuse the Linux CI build. Run the protocol tests against the updated checkout.

```sh
ctest --test-dir build --output-on-failure \
  -R '^(bedrock_update_selftest|protocol_audit_selftest|packet_selftest|wire_selftest|bridge2193_selftest|handler_dispatch_selftest)$'
```

The Linux CI job runs the smoke matrix on protocol preparation PRs and supports a manual run with `bedrock_smoke` enabled. It reuses the client from the same job. To run locally with a built client and Xvfb on Linux x64, or a built client and native BDS on Windows x64, use the following command with the client executable's path.

```sh
python3 -B tools/bds_smoke.py build/Perlin --cache /tmp/bds-archives --out /tmp/bedrock-smoke
```

On macOS, pass `--wine /path/to/wine --wine-prefix /path/to/local/test-prefix` to launch Windows BDS. You can pass `--samples /path/to/bedrock-samples` to reuse copies of downloaded vanilla samples. Perlin runs hidden with `--offline`, test settings, and a disposable profile. Use repeatable `--case VERSION:PROTOCOL=ARCHIVE.zip` arguments instead of `--cache` while validating a new server archive before updating the committed matrix.

The suite verifies NetherNet login, the content of a downloaded resource pack, world start, local-player initialization, terrain loading, and movement and block breaking confirmed by BDS. It writes the results and redacted logs to `--out`. Use the codec and handler tests to cover older protocols outside the BDS matrix. For changes to a specific feature, add a focused regression or note the in-game verification in the PR.
