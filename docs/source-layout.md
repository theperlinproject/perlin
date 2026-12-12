# Source layout

Perlin shares its application, screens, input, world rendering and resource systems between editions. Keep wire-format and edition-specific game rules at the session boundary. The UI should consume the common view model rather than duplicate screens for Java and Bedrock.

## Session implementation

`src/client/systems/multiplayer/GameSession.hpp` is the shared world and UI-facing facade. `GameSession.cpp` contains lifecycle and edition dispatch, not wire codecs.

- `session/`: shared world reset and event adapters.
- `bedrock/Session.hpp` / `Session.cpp`: transport, ordered receive pipeline, encryption and compression ownership. The GameSession facade delegates to this class.
- `bedrock/Login.cpp`, `Transfer.cpp`, `Transport.cpp`, `Update.cpp`, `Spawn.cpp`: login/transfer state, packet dispatch and world loading.
- `bedrock/Chunks.cpp`, `Movement.cpp`, `Interaction.cpp`, `Inventory.cpp`, `PlayerState.cpp`, `ServerUi.cpp`, `WorldExtras.cpp`: edition-specific behavior and state adapters.
- `bedrock/handlers/`: generated-protocol packet registration and categorized handlers.

Java sessions live in `java/`:

- `Session.hpp` / `Session.cpp`: abstract Java session, connection ownership and version factory.
- `1.8.9/Session.hpp` / `Session.cpp`: protocol 47 codecs and movement history.
- `1.12.2/Session.hpp` / `Session.cpp`: protocol 340 codecs, movement history and teleport replies.
- `1.12.2/Play.cpp`: protocol-340-only packet application.
- `shared/JavaSession.cpp`: Java connection lifecycle and packet routing.
- `shared/packets/`: player, entity, world and interface packet application.
- `shared/JavaSessionWorld.cpp`, `JavaSessionMovement.cpp`, `JavaSessionInventory.cpp`, `JavaSessionEntities.cpp`, `JavaSessionSkins.cpp`: shared game state adapters.
- `shared/PacketSupport.hpp`, `JavaSessionInternal.hpp`: private shared helpers.

Keep edition transport state inside its session, common presentation data in the facade, and version-specific rules in the corresponding version directory. The facade still owns shared game state; the Bedrock-specific game state has not all been extracted into the transport class. Preserve strict floating-point compilation for simulation source files and update the source audits with every split.

Version-specific 1.12.2 travel, collision, boat, mining and item-use rules live in `src/world/movement/java/1.12.2/`. Select protocol 340 normally in the server browser; no developer flag is needed. Some gameplay, dynamic block shapes, hand animations and mod-loader negotiation still require implementation or parity testing.

## Thread ownership and scheduling

- The connection lane has one reusable worker and is independent of server-list pings and asset work. The existing frame/render loop retains ownership of graphics submission. The game session serializes its update calls; transfer workers have explicit thread-local ownership rather than polling another thread's ID.
- `ThreadPool` has bounded pending CPU queues, priority fairness, nonblocking `TrySubmit`, caller participation in parallel ranges, exception propagation, and explicit drain/join. Render mesh admission respects queue capacity. A saturated lane must not hold a completed parallel range hostage.
- `TaskGroup` uses a lazily started, reusable group of two to six I/O workers by default, with cooperative cancellation and joined shutdown. Accepted I/O jobs remain queued until they run; the pending I/O queue is not bounded. Blocking calls that ignore cancellation can still delay shutdown.
- The Bedrock chunk coordinator preserves packet ordering and generation checks. It waits on condition variables and applies a soft receive watermark at batch boundaries: 512 queued/active chunk packets or 16 MiB of chunk payloads (8 MiB on mobile, 4 MiB on 32-bit mobile). One received batch can exceed the watermark; packets are not silently dropped. Replay/injection can bypass the receive watermark. Idle Java sessions do not retain the Bedrock chunk coordinator or decode pool.
- Keep transport/codec transitions ordered, GPU work on its existing owner, and cancellation/generation checks at world publication. Drain accepted work before destroying its owner. These changes do not yet constitute a single process-wide scheduler for every subsystem, nor establish measured FPS or latency improvements.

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
