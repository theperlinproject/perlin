# Source layout

Perlin shares its application, screens, input, world rendering and resource systems between editions. Keep wire-format and edition-specific game rules at the session boundary. The UI should consume the common view model rather than duplicate screens for Java and Bedrock.

## Session implementation

`src/client/systems/multiplayer/GameSession.hpp` is the session interface. Its implementation is separated by responsibility:

- `GameSession.cpp`: connection, login, packet transport, session lifecycle and transfer.
- `session/GameSessionChunks.cpp`: chunk dispatch, worker synchronization, blob caching, streaming, LOD and chunk request scheduling. The dispatch-generation scope remains local to this translation unit.
- `session/GameSessionMovement.cpp`: movement packets, corrections, actions and respawn.
- `session/GameSessionEvents.cpp`: chat, sound, particles, local actors, skin updates and world clock.

The Java session has its own version hierarchy under `src/client/systems/multiplayer/java/`:

- `Session.hpp` / `Session.cpp`: abstract Java session, connection ownership and version factory.
- `1.8.9/Session.hpp` / `Session.cpp`: protocol 47 packet encoding, metadata and movement history.
- `1.12.2/Session.hpp` / `Session.cpp`: protocol 340 encoding, metadata, movement history and teleport replies.
- `1.12.2/Play.cpp`: protocol-340-only packet application to the shared game state.
- `shared/JavaSession.cpp`: common Java lifecycle and play-state dispatch.
- `shared/JavaSessionWorld.cpp`, `JavaSessionMovement.cpp`, `JavaSessionInventory.cpp`, `JavaSessionEntities.cpp`, `JavaSessionSkins.cpp`: shared world, input, inventory, entity and skin adapters.
- `shared/JavaSessionInternal.hpp`: private common helpers.

`GameSession` owns one Java session object when in Java mode. It remains the common world and UI-facing facade; version-specific wire history is never shared between two connections. Use `java::session::Create` to add new protocol implementations rather than cloning the game facade. Keep protocol-specific play operations in their version folder, and shared view updates in `shared/`. CI audits and strict floating-point source lists must be updated when moving files.

Version-specific 1.12.2 travel, collision and item-use rules live in `src/world/movement/java/1.12.2/`. Unchanged primitives are shared with 1.8.9. The 1.12.2 development flag remains experimental: not all gameplay, dynamic block shapes, hand animations and mod-loader negotiation are implemented yet.

Edition-specific network behavior belongs in the protocol/session implementation, not in a second screen stack.

## Shader renderer

`src/client/systems/renderer/gpu/JavaPack.hpp` owns the shader pack lifecycle and resource state.

- `JavaPack.cpp`: loading, pipeline and program creation, GPU resource management and compute dispatch.
- `pack/JavaPackAtlas.cpp`: block and item mapping, atlas construction, tile updates and vertex conversion.
- `pack/JavaPackFrame.cpp`: frame setup, geometry gathering, shadow and terrain passes, sky, final output and GPU timing.
- `pack/ProgramHelpers.hpp`: private helpers shared by program creation and frame recording. Do not expose these as a public renderer API.

Register new GPU translation units in the GPU subdirectory's `CMakeLists.txt`. The main client uses recursive source discovery.

## Screens and HUD

- `screen/screens/InventoryScreen.cpp` builds native inventory/container scenes from `InventoryView`. Ordinary chests and other containers use this common path.
- `InventoryScreenUpdate.cpp` handles inventory interaction and session-driven view state. `CreativeScreenUpdate.cpp` handles the creative catalog and interaction loop.
- `ChestScreen.cpp` is the adapter for a resource pack that supplies its own chest namespace. It prepares custom layouts asynchronously; the native container remains available if a custom layout is unavailable.
- `PauseScreenOptions.cpp` owns the settings model selection and common menu interaction. `options/OptionsModel.hpp` defines the row model, `options/PauseVideoOptions.cpp` builds display and shader/pack settings, and `options/PauseInputOptions.cpp` builds input, sound, mod, skin and keybind settings.
- `ui/SceneKit.cpp` provides `ContainerBackdrop` for inventory, creative and authored chest screens. Place it at the viewport root, not in the centered content panel. Use `ScaledGuiExtent` for framebuffer-to-GUI extents so odd framebuffer sizes do not leave uncovered pixels.
- HUD text backplates are separate from screen dimming. `HudData.cpp` supplies text/animation bindings, `HudRenderers.cpp` renders native HUD widgets, and `BackdropPolicy.hpp` limits suppression of authored HUD backplates to text widgets. Keep functional slot graphics, bars and active chat controls intact.

## Regression checks

The existing `java189_gui_backdrop_selftest`, `java189_screens_selftest` and new `hud_text_background_selftest` cover shared backdrop geometry, GUI scale rounding, and independent text/backplate opacity. The web workflow's `web_wgsl_resources_selftest` covers both abstract and explicitly unsigned Tint resource bindings. Run full platform builds and exercise vanilla and server-authored layouts when changing these boundaries.
