# Java 1.8.9 parity: pass 4 (packets and client behaviour)

This pass checks the protocol 47 packet handling and the client behaviour that produces packets against the supplied 1.8.9 client JAR (SHA-256 `14f0d96d1a56fb4f5c3b2233d00699525893fe5ce3dcf181e7de59120595d298`), using the reference classes `bcy` (NetHandlerPlayClient), `bew` (EntityPlayerSP), `bda` (PlayerControllerMP), `ave` (Minecraft), `el` (the packet registry) and the container classes. No game binaries are included.

The goal is that a server, its anti-cheat and its plugins see the packet sequence a vanilla client would send, and that Perlin tolerates everything a vanilla client tolerates.

## Outgoing packets

### Movement (`EntityPlayerSP.onUpdate`)

- The reported position and rotation start at zero for each new player entity. S08 teleports no longer reset them: vanilla sends the C06 reply directly, so the next tick still reports the new position. The position tick counter is incremented before it is reset, so an idle player resends the position after 20 stationary ticks (every 21st tick).
- A riding player sends C05 (look) followed by C0C (steer: `moveStrafing` and `moveForward` after the sneak scale and the 0.98 decay, jump and sneak flags), and no sprint or sneak C0B. Sneaking in C0C is how a rider dismounts. Horse jumps charge as in `onLivingUpdate` and are sent as C0B `RIDING_JUMP` with the jump power.
- C13 (abilities) is sent before the C0B and C03 packets of the tick, with the invulnerable flag taken from S39 and the game type (it used to be guessed). Java spectators no longer send a spurious "start flying" C13.
- Movement packets continue while sleeping, as vanilla does. Sneak is not reported while asleep (`isSneaking` is `movementInput.sneak && !sleeping`).
- Yaw is sent unwrapped, as `rotationYaw` accumulates. Mouse look in a Java session goes through `EntityRenderer`/`Entity.setAngles`: mouse movement is quantized to whole counts and every step is `f1 * 0.15` degrees for a slider value derived from Perlin's sensitivity (0.15 degrees per count, Perlin's default, is the vanilla default). Rotation changes therefore have the constant step that rotation checks expect. Sensitivities above the vanilla maximum (0.614 degrees per count) are capped.
- After an S08, yaw and pitch are stored as `yaw % 360` and `pitch % 360` (Java float remainder), and the reply carries those values.

### Clicks (`Minecraft.runTick` and `PlayerControllerMP`)

Key presses are queued per frame and consumed in the game tick, as `KeyBinding.isPressed` is. The click handlers run before the tick's movement packet. A new file, `JavaInteraction.cpp`, ports:

- `clickMouse`: C0A first, then C02 `ATTACK` or the block click; a miss sets the 10-tick cooldown outside creative mode. Attacking a player, minecart, boat or end crystal while sprinting (or with Knockback) slows the attacker by 0.6 and stops sprinting, as `attackTargetEntityWithCurrentItem` does on the client.
- `sendClickBlockToController` and the block-breaking state machine: C07 `START`, `ABORT` (with the new face when switching targets) and `STOP`, damage accumulated once per game tick, the 5-tick `blockHitDelay` after a break, one C0A per tick while the button is held, instant breaks without `STOP`, and `ABORT` only after a screen closes. Creative players still send `START` while holding a sword. The world border and adventure-mode rules are checked before any packet.
- `rightClickMouse`: nothing while a block is being broken, a 4-tick repeat delay, C02 `INTERACT_AT` followed by `INTERACT` (armor stands only get `INTERACT_AT`), C08 on a block followed by a swing when the block or item handled it, and otherwise the follow-up C08 use packet (position -1, face 255). A held block that cannot be placed sends no block C08 at all. These decisions use the client-side `onBlockActivated`, `canPlaceBlockOnSide`, `onItemUse` and `interactWith` results, kept in `world/movement/java/1.8.9/Interaction.hpp` (iron doors and trapdoors, fences, jukeboxes, flower pots, TNT and the item rules were checked in the JAR).
- Successful block placements are predicted locally (state, orientation and stack size), as vanilla does before the server's S23. Thrown items shrink the client stack; fishing rods swing after C08.
- Items enter the in-use state only when `onItemRightClick` would (swords, a bow with arrows or in creative, food when hungry and not invulnerable, drinkable potions, milk). The use ends with C07 `RELEASE_USE_ITEM` when the key is released, or without a packet when the server sends entity status 9 or the held stack changes.
- Middle click picks the block's item in the hotbar; creative players get the stack sent with C10 (entities give spawn eggs and object items).

### Held item, inventory and other packets

- C09 is only sent by `syncCurrentPlayItem`: at the start of each tick and before every interaction, only when the slot differs from the last one sent. An S09 from the server is therefore echoed once, as vanilla does. Scrolling several slots within a tick sends one C09.
- Opening the inventory sends C16 `OPEN_INVENTORY_ACHIEVEMENT`; riding a horse sends C0B `OPEN_INVENTORY` instead.
- Chat strips the characters the server kicks for (section sign, control characters, DEL), trims, and keeps the first 100 UTF-16 units instead of rejecting longer or non-ASCII messages.
- Tab completion carries the looked-at block. Client settings are resent when the render distance changes.
- Signs are written as vanilla's Gson output (a JSON string literal with HTML escaping).
- Credits after the End portal (S2B reason 4) end with C16 `PERFORM_RESPAWN`, so the player is no longer stuck.
- Server addresses resolve `_minecraft._tcp` SRV records when the port is 25565, and the handshake carries the SRV target, as `ServerAddress.fromString` does (Windows desktop, Linux, macOS and the BSDs).

### Containers (`Container.slotClick`)

The click model is now a port of the 1.8.9 `slotClick` and of each container's `transferStackInSlot` (player, chest, crafting table, furnace, dispenser, hopper, brewing stand, enchanting table, anvil, beacon, villager, horse). This includes double-click collection (mode 6), the drag state machine with creative middle-drag, number keys that move the old hotbar item into the inventory when the slot belongs to a container, shift-click crafting that repeats while the recipe stays complete, crafting results that are always taken whole, fuel/smelting/potion-ingredient slot rules and slot limits. The clicked-stack value in C0E matches what the server computes, so ordinary clicks are no longer rejected and resynchronized. Each container has its own transaction counter.

## Incoming packets

- S32 transactions are answered for window 0 and the open window, as vanilla does, without blocking the inventory. Only a rejection of one of Perlin's own clicks waits for the server's resync. Servers that send transaction pings no longer lock the inventory.
- S2E closes any screen regardless of the window id. S2F treats the window id as a signed byte, always updates hotbar slots for window 0, and ignores other window-0 slots while a container is open. S30 assigns as many slots as are sent. S2D opens unknown typed windows with slots as chests, opens horse inventories, and no longer replies with C0D.
- S07 respawn creates a new player: empty inventory, hotbar slot 0, a new player container, default movement speed, no vehicle or camera entity, and capabilities from the game type.
- S1B tracks the local player's vehicle, and a destroyed vehicle dismounts its rider. S43 only accepts existing entities.
- S1D amplifiers are signed (Jump Boost 128 disables jumping) and durations are signed. S1C sprint flags from the server reset the local sprint state, as `isSprinting` reads the entity flag. S1A status 9 finishes the local item use.
- S2B uses the vanilla rain flags and rounds the game mode with `floor(f + 0.5)`; it also handles the bed message, arrow hit and elder guardian sounds.
- S27 explosions play their sound and particles.
- Scoreboard objectives are only created when new and only updated or removed when they exist; display slots referring to missing objectives are cleared. Team creation of an existing team, changes to a missing team and invalid removals behave as the reference client's exceptions do.

### Leniency

The reference client only disconnects when a packet cannot be decoded. Perlin used to disconnect on values it considered out of range. These are now accepted (and ignored where they cannot be applied): hotbar slots outside 0..8, beds, tile entities and sign editors outside the build height, non-finite health, experience, sound volumes, attributes, ability speeds and particle positions, negative effect durations, unknown particle ids (barrier), block action ids above 4095 (masked), unknown block states in block changes, out-of-range map patches, short chunk arrays, full unloads with any data length, unknown scoreboard display slots, out-of-range world borders, long plugin channel names and unreadable brands, uncompressed frames above the compression threshold, and any login name of up to 16 characters with a valid UUID.

## Verification

Standalone C++23 builds and runs passed for `java189_controller_selftest` (new, 96 checks: movement packet selection, container clicks, SRV parsing, client-side predictions, text filtering and lenient decoding), `java189_wire_selftest`, `java189_protocol_selftest`, `java189_inventory_selftest`, `java189_teams_selftest`, `java189_events_selftest`, `java189_play_selftest`, `java189_world_selftest`, `java189_parity_selftest`, `java189_mining_selftest` and the loopback `java189_connection_selftest`. Every changed translation unit, and every file that includes a changed header, passed a syntax-only compile against generated protocol headers and the pinned dependencies.

The full client was not linked or run, and no live server (including Hypixel) was joined. The tests are fixtures, not a differential simulation against a running Java client.

## Known gaps

Pass 5 (`java189-parity-pass5.md`) closes the gaps below.


- The client brand is still `Perlin`, and server resource packs are still declined (C19 status 1); servers that require a pack will refuse the player.
- GUIs that vanilla drives with custom payloads are not implemented: anvil renaming (`MC|ItemName`), book editing and signing, beacon effects, command blocks, villager trade selection (`MC|TrSel`, and `MC|TrList` is not parsed) and the spectator teleport menu (C18).
- Creative inventory tabs do not send C10; only middle click does.
- Client-side placement prediction and the `onItemUse`/`interactWith` predictions cover the common blocks, items and mobs, not every special case.
