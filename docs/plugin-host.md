# Plugin host

How Perlin runs plugins. What a plugin can call, the manifest, the build steps and the event model are defined by [perlin-api](https://github.com/theperlinproject/perlin-api) and documented there; this page covers only what Perlin, as the host, does with them.

## Lua scripts

Perlin loads `.lua` and `.luau` files in isolated Luau VMs. They use the same permissions, event dispatch and mod controls as WASM. Start with [Coordinates](../examples/luau/Coordinates.luau) or read the Lua guide under `docs/luau.md` in the matching perlin-api checkout. The editor is available under **Mods → Details → Edit Script** for unpacked scripts.

## WebAssembly engines

| Platforms | Engine |
|-----------|--------|
| Windows, Linux, macOS, 64-bit Android | Wasmtime, compiles to native code (wasm32 and wasm64 modules) |
| 32-bit Android, BSD, Xbox, iOS, web | wasm3, an interpreter (wasm32 modules only) |

Ship wasm32 modules if the plugin should run everywhere.

Compiling a module takes from a fraction of a second to a few seconds. The game goes on meanwhile and the plugin stays in the `loading` state. The native code is then kept in `mods/.compiled`, named by the SHA-256 of the module, for the next start. Perlin keeps the 16 modules used last, checks each file before it runs it, and compiles again after an update of the engine or on another processor. Plugins cannot write to that folder.

## Lifecycle

`ModManager::Start(dir)` scans `dir` for mods. Each mod is a folder (`mods/<name>/`) or a zip (`mods/<name>.zip` or `.perlinmod`), the same way texture packs and shader packs are laid out. A zip may hold the files at its top level or inside one folder; it is unpacked into `mods/.unpacked/<name>/`. Inside, the module is the `.wasm` named by `main` in `manifest.json` (or `mod.json`), or else the first `.wasm` in the folder; `manifest.json` and `pack_icon.png`/`icon.png` (or the manifest's `icon`) are optional. A loose `<name>.wasm` left directly in `mods/` is moved into `mods/<name>/` together with its `<name>.json` (which becomes `manifest.json`) and `<name>.png`. Each module gets its own instance and worker thread. The worker compiles and loads the module and runs its asynchronous frames and tasks. With the compiling engine, the other events run on the thread of the game, which saves waking another thread each time, and the worker interrupts an event that does not end. The interpreter cannot be interrupted, so there the worker runs every event.

A plugin is in exactly one of these states (`ModInfo::state`):

| State | Meaning |
|-------|---------|
| `approval` | the manifest asks for a dangerous permission the user has not approved; nothing runs |
| `disabled` | switched off by the user |
| `loading` | module is being compiled or instantiated |
| `running` | loaded and receiving events |
| `unresponsive` | an event computed longer than its budget, an event or loading never finished; the instance was interrupted and its commands, key binds, layers and textures were dropped |
| `error` | the module is invalid or `init` failed; `ModInfo::error` has the reason |

Only processor time counts against an event's budget (at least 50 ms). An event that took longer because its worker waited, for example on a busy machine, is logged and the plugin keeps running. An event that has not finished after 2 seconds stops the plugin in every case.

Changing a `.wasm`, a `.lua` or `.luau` script, or the manifest on disk reloads that plugin (`SetAutoReload` turns this off). A plugin that starts or reloads while the player is in a world receives `Connected`, and `ModsLoaded` once every plugin runs. A failure in one plugin does not stop the others: events are delivered to each plugin separately, and a plugin that blows its time budget is stopped alone.

## Resource ownership

Everything a plugin registers (commands, key binds, UI and graphics layers, textures, input grabs, settings) is stored in that plugin's record and cleared when it is revoked, unloaded or reloaded. Plugins read and write files only under their own storage root; paths from the guest are validated as relative before use.

## GPU host performance

Retained GPU layers share immutable, sorted snapshots until their commands, stage, order or lifetime change. Re-submit only when necessary; identical submissions reuse the decoded stream. Within a render pass, unchanged pipeline, descriptor and vertex/index bindings are reused. Adjacent fully superseded uploads are collapsed before rendering; partial writes and ordering boundaries remain intact. Shader packs and initial texture uploads transfer ownership to the host without retaining unnecessary CPU copies. The GPU ABI and shader pack format are unchanged. Plugins should still prefer persistent resources, instancing and batched command streams over creating pipelines or textures on each frame.

## Permissions

Permissions that the host classifies as dangerous (`ModManager::DangerousMask`) must be approved by the user. The approved set is stored per plugin and passed in with `SetApproved`; a manifest that later asks for more goes back to `approval`.

The sandbox is the WebAssembly one: a module can only reach the host through the registered ops, and ops check the caller's permissions. Perlin does not limit CPU beyond the per-event time budget, and this page makes no claim about memory limits.

## Revision 16 packet handling

The [packet guide](https://github.com/theperlinproject/perlin-api/blob/main/docs/PACKETS.md) covers permissions, body formats, queue limits and examples. The host checks permissions before dispatch and queues packet data per session. Plugins run on the plugin pump. A filter never calls into WebAssembly while a transport lock is held.

CMake fetches the pinned SDK for Perlin and standalone Perlite. Set `PERLIN_API_SOURCE_DIR` to use a local checkout.

## Revision 17 client access

The SDK includes [the new operations and option keys](https://github.com/theperlinproject/perlin-api/blob/main/docs/REVISION17.md) and [the client coverage report](https://github.com/theperlinproject/perlin-api/blob/main/docs/CLIENT-COVERAGE.md). Build from the paired SDK when targeting this release.

## Revision 18 client access

The SDK adds [29 operations](https://github.com/theperlinproject/perlin-api/blob/main/docs/REVISION18.md). The configure-time contract requires revision 26 or later and checks the operation IDs.

## Revision 19 client access

Use the [revision 19 SDK](https://github.com/theperlinproject/perlin-api/blob/main/docs/REVISION19.md) with the Perlin 99 client. See [Android game mode](android-game-mode.md) for integration and device checks.

## Revision 20 client access

The [revision 20 SDK](https://github.com/theperlinproject/perlin-api/blob/main/docs/REVISION20.md) adds shared binding controls and client operations. Review the [coverage report](https://github.com/theperlinproject/perlin-api/blob/main/docs/CLIENT-COVERAGE.md) for limitations.

[Revision 21 client operations](https://github.com/theperlinproject/perlin-api/blob/main/docs/REVISION21.md)
