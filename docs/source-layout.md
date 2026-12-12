# Source layout

## Start here

Start at [main.cpp](../src/main.cpp) for startup and [client/application](../src/client/application/) for the frame loop and session lifetime. Follow a feature from its screen or input handler into the owning system. For example, an inventory click goes from the [inventory screen](../src/client/screen/screens/inventory/InventoryScreenUpdate.cpp) through [session routing](../src/client/systems/multiplayer/session/Inventory.cpp) to [Bedrock clicks](../src/client/systems/multiplayer/bedrock/inventory/Clicks.cpp) or [Java actions](../src/client/systems/multiplayer/java/shared/InventoryActions.cpp).

| Directory | What belongs here |
| --- | --- |
| [src](../src/) | Client, world simulation, networking, graphics and shared utilities. |
| [platforms](../platforms/) | Platform entry projects, manifests, icons, installers and distribution assets. Android's Gradle project is in `platforms/android`. Web shell, loader and browser library live in `platforms/web`. Linux packaging includes `linux/appimage` and `linux/flatpak`. |
| [resources](../resources/) | Files embedded by `cmake/PerlinEmbed.cmake`. Paths relative to this directory are runtime resource names. |
| [tools](../tools/) | Code generators, audits, CI helpers and packaging scripts. Bedrock input schemas live in `tools/protogen/specs`. The static mod catalog and its validator and resolver live in `tools/mods`. |
| [tests](../tests/) | Standalone test programs, scripts, fixtures and reference data. The tests that require the application itself live in `src/client/selftest`. |
| [cmake](../cmake/) | Build dependencies, target setup, source groups, compiler flags and test registration. |
| [docs](./) | Design notes, platform instructions, protocol audits and contributor guides. |

## Sessions and protocol versions

[GameSession](../src/client/systems/multiplayer/GameSession.hpp) is the common interface used by screens, gameplay, replay and the mod host. Its implementation in [GameSession.cpp](../src/client/systems/multiplayer/GameSession.cpp) connects, updates and retires a session. The directories below are relative to `src/client/systems/multiplayer`.

- `session/` contains the views, state and operations used across editions. Start with `Views.hpp` for records returned to consumers, `ConnectionState.hpp` for connection lifetime, `World.cpp` for world transfer and rewind, `PlayerReset.cpp` for reset rules and `NetworkStats.cpp` for packet accounting. `Inventory.cpp` and `Interaction.cpp` select the edition for user actions.
- `bedrock/Session.cpp` owns transport and batch processing. `Login.cpp`, `Transfer.cpp`, `Update.cpp` and `Spawn.cpp` handle transitions. Incoming packets pass through `ChunkWorker.cpp` or the registrations in `bedrock/handlers/`. The chunk pipeline owns its queue, ordering and cancellation. `ChunkRequests.cpp` schedules columns and `Chunks.cpp` decodes and publishes them.
- `bedrock/inventory/` contains request tracking, moves, clicks, recipes, creative actions and container updates. Read `Requests.cpp` when changing prediction, rollback or acknowledgement order.
- `java/Session.cpp` selects the version. `java/1.8.9/` handles protocol 47, `java/1.12.2/` handles protocol 340 and `java/1.20.1/` handles protocol 763. Look in the version's `Session.cpp` for hand, placement, interaction and movement encoding. `java/1.12.2/Play.cpp` applies packets unique to that protocol.
- `java/shared/JavaSession.cpp` owns connection and update flow. `PlayState.cpp` resets connection and world state. Start incoming play packets at `java/shared/packets/Dispatch.cpp`, then follow the player, entity, world and interface handlers. `JavaSessionInventory.cpp` synchronizes windows. `JavaSessionMovement.cpp`, `JavaSessionWorld.cpp`, `JavaSessionEntities.cpp` and `JavaSessionSkins.cpp` adapt the corresponding game state.

Wire codecs live under `src/network/bedrock` and `src/network/java`. Use the version directories under `src/network/java`, `src/world/movement/java` and `tests/java` for rules and fixtures specific to 1.8.9, 1.12.2 or 1.20.1. See [Java 1.20.1 coverage](java1201.md) for registry generation and differential tests. Bedrock movement regressions live under `tests/bedrock/movement`. Shared simulation is in `src/world/movement`. The local player selects `JavaMovement.cpp` or `BedrockMovement.cpp` under `src/client/systems/player`.

The Bedrock generator reads `tools/protogen/specs`, resolves declarations in `schema.py`, translates legacy fields in `bridge.py` and emits C++ from `protogen.py`. Generated includes keep their `protocol/` prefix. Leave bundled certificate bytes in `src/network/CaBundle.cpp` and the generated Java creative catalog in `src/network/java/1.8.9/JavaCreative189.hpp` intact.

## Thread ownership and scheduling

- The connection lane has one reusable worker and is independent of server-list pings and asset work. The existing frame/render loop retains ownership of graphics submission. The game session serializes its update calls; transfer workers have explicit thread-local ownership rather than polling another thread's ID.
- `ThreadPool` has bounded pending CPU queues, priority fairness, nonblocking `TrySubmit`, caller participation in parallel ranges, exception propagation, and explicit drain/join. Render mesh admission respects queue capacity. A saturated lane must not hold a completed parallel range hostage.
- `TaskGroup` uses a lazily started, reusable group of two to six I/O workers by default, with cooperative cancellation and joined shutdown. Accepted I/O jobs remain queued until they run; the pending I/O queue is not bounded. Blocking calls that ignore cancellation can still delay shutdown.
- The Bedrock chunk coordinator preserves packet ordering and generation checks. It waits on condition variables and applies a soft receive watermark at batch boundaries: 512 queued/active chunk packets or 16 MiB of chunk payloads (8 MiB on mobile, 4 MiB on 32-bit mobile). One received batch can exceed the watermark; packets are not silently dropped. Replay/injection can bypass the receive watermark. Idle Java sessions do not retain the Bedrock chunk coordinator or decode pool.
- Keep transport/codec transitions ordered, GPU work on its existing owner, and cancellation/generation checks at world publication. Drain accepted work before destroying its owner. These changes do not yet constitute a single process-wide scheduler for every subsystem, nor establish measured FPS or latency improvements.

The chunk commit lock protects world publication. Queue bookkeeping is separate so decoding can run outside the commit lock. Acquire both sessions' commit locks together during a world transfer. Inventory revisions and the open request timestamp share the status lock. Form closure and queued forms share the UI lock. Chat, sound and particle producers append to one inbox. Consumers take the buffers and process them outside the lock. The receive lock protects packet identity, totals and the per-ID counters together.

## Rendering and presentation

- `src/client/systems/model/EntityTracker.cpp` owns tracked actors and `EntityMotion.cpp` updates movement. Under `src/client/systems/entity`, start at `EntityRenderer.cpp` and follow animation, pose, draw, effects, overlays or block entity drawing.
- `src/client/systems/renderer/chunk/ChunkMesher.cpp` orchestrates a mesh. Under `mesh/`, `BlockLookup.cpp` resolves appearances, `FaceLighting.cpp` computes lighting, and `Cubes.cpp`, `Shapes.cpp` and `Models.cpp` emit geometry.
- `src/client/systems/renderer/gpu/` groups frame and post-processing passes in `passes/`, buffer movement and readback in `transfer/`, chunk selection, uploads and culling in `terrain/`, and shader pack resources and drawing in `pack/`. `JavaPack.cpp` owns pack lifetime. Shader conversion lives in `src/client/systems/javashaders`.
- `src/client/platform/sdl/` separates application lifetime, window controls, input and dialogs. Native window and input code belongs here. Distribution assets belong under `platforms/`.

## Screens and HUD

The screen families live under `src/client/screen/screens/`. Start at `connection/`, `title/`, `pause/`, `inventory/`, `forms/` or `books/`. Settings models and input and video options are in `pause/options/`.

- `inventory/InventoryScreen.cpp` builds the native container scene from `InventoryView`. `InventoryScreenUpdate.cpp` handles interactions. `CreativeScreenUpdate.cpp` handles the catalog. `ChestScreen.cpp` adapts a resource pack's custom chest layout while retaining the native fallback.
- `src/client/ui/UiLayout.cpp` coordinates the evaluation stages under `layout/`. `UiLibrary.cpp` loads UI definitions. `SceneKit.cpp` provides the shared `ContainerBackdrop`. Attach it at the viewport root and use `ScaledGuiExtent` so odd framebuffer sizes leave no uncovered pixels.
- `HudData.cpp` supplies HUD bindings and `HudRenderers.cpp` draws widgets. `BackdropPolicy.hpp` limits suppression to authored text backplates. Keep slot graphics, bars and chat controls intact.

## Build and verification

[CMakeLists.txt](../CMakeLists.txt) orders configuration, target creation and packaging. `cmake/PerlinApplication.cmake` discovers client sources. Register GPU translation units explicitly in `src/client/systems/renderer/gpu/CMakeLists.txt`. Maintain reusable source groups in `cmake/PerlinSourceGroups.cmake`. Update `cmake/PerlinOptimization.cmake` and `tools/check_simulation_compile_options.py` together when splitting simulation code.

`cmake/PerlinTests.cmake` loads the domain files under `cmake/tests/`. Use `perlin_selftest` for a standard standalone C++ test with no arguments. Register tests with fixtures, extra dependencies or custom commands in the corresponding domain file.

Run the source checks before building. Run `tools/check_simulation_compile_options.py` against the configured compile database. For Java protocol changes use `java_version_session_selftest` and the version-specific fixtures. For Bedrock schema changes run `tests/protocol_audit_selftest.py` and compare generated output for all configured profiles.

The existing `java189_gui_backdrop_selftest`, `java189_screens_selftest` and `hud_text_background_selftest` cover shared backdrop geometry, GUI scale rounding, and independent text/backplate opacity. The web workflow's `web_wgsl_resources_selftest` covers both abstract and explicitly unsigned Tint resource bindings. Run full platform builds and exercise vanilla and server-authored layouts when changing these boundaries.
