# Java 1.8.9 parity, pass 5

This pass closes the gaps listed at the end of `java189-parity-pass4.md`. Every behaviour
below was checked against the 1.8.9 client jar (bytecode, and for data tables by running the
client's own `Bootstrap.register()` and reading the results).

## Client brand

`MC|Brand` now sends `vanilla`, exactly as an unmodified client does.

## Server resource packs (S48 / C19)

`NetHandlerPlayClient.handleResourcePack` and `ResourcePackRepository.downloadResourcePack`
(`java/shared/Forms.cpp`):

- `level://` URLs load `saves/<name>` from the data folder: C19 ACCEPTED (3) when the file
  exists, otherwise FAILED_DOWNLOAD (2).
- Per server the choice is remembered in `java-server-resource-packs.json` (the vanilla
  "Server Resource Packs: Prompt / Enabled / Disabled" setting). Prompt shows the vanilla
  yes/no question; Yes sends ACCEPTED and downloads, No sends DECLINED (1); closing the
  prompt answers nothing, like closing the vanilla `GuiYesNo`.
- Downloads go to `server-resource-packs/<sha1>` (or `legacy` for a hash that is not 40
  lowercase hex digits), reuse a cached file whose SHA-1 matches, send the vanilla headers
  (`X-Minecraft-Username`, `X-Minecraft-UUID` without dashes, `X-Minecraft-Version: 1.8.9`),
  follow same-protocol redirects, cap the size at 50 MiB, and keep the ten newest files.
- Like 1.8.9's `HttpUtil` (which swallows download errors), the pack is then applied and
  SUCCESSFULLY_LOADED (0) is sent once the resource reload finished.
- The pack is mounted as the highest texture layer (`TexturePack::SetServerOverlay`) and
  removed when the Java session ends (`Minecraft.loadWorld(null)`).

## Container screens

All drawn from the Java texture sheets with the 1.8.9 slot layouts:

- **Enchanting** – the three offers with level icons and costs; the tooltip shows the
  clue, level requirement, lapis and level cost. A click runs
  `ContainerEnchantment.enchantItem` locally and sends C11 only when it passes. Removing the
  item clears the offers as the client does.
- **Anvil** – the name field (30 characters, `ChatAllowedCharacters` filtering, focus by
  click). `MC|ItemName` is sent on every key the focused field handles and whenever slot 0
  changes (`GuiRepair.sendSlotContents` via `detectAndSendChanges`); an unchanged name of an
  unnamed item is sent as `""`. The output slot honours `canTakeStack` (level and cost), and
  taking it spends the levels and clears the inputs locally. Cost text and "Too Expensive!".
- **Beacon** – the power buttons rebuilt from the container fields, selection changes the
  local fields, Done sends `MC|Beacon` (primary, secondary) and closes without C0D, Cancel
  closes without C0D – both exactly like `displayGuiScreen(null)` in `GuiBeacon`.
- **Villager** – `MC|TrList` is parsed for the open window, the current recipe is shown with
  its out-of-stock mark, next/previous send `MC|TrSel`, the result slot is predicted with
  `InventoryMerchant.resetRecipeAndSlots` (`canRecipeBeUsed` including NBT subsets), and
  taking it runs `doTrade` and counts the use.
- **Brewing stand, hopper, dispenser/dropper, horse** now use their own layouts too.

## Creative inventory (C10)

`GuiContainerCreative.handleMouseClick` is ported (`GameSession::JavaCreativeClick`):

- The twelve 1.8.9 tabs with their icons and contents, generated from the 1.8.9 client
  (`network/java/1.8.9/JavaCreative189.hpp`, 1302 stacks incl. enchanted books, plus the search list).
- Tab items: pick up, shift for a full stack, right click to shrink, number keys fill a
  hotbar slot, middle click clones, drop key throws (C10 slot -1).
- Hotbar in item tabs: `ContainerCreative.slotClick` (shift deletes), then C10 for the slot,
  or for all nine after a drag.
- Survival tab: `inventoryContainer.slotClick` followed by `detectAndSendChanges` against
  the container's own copy, so C10 is sent for every changed slot – including the full sync
  vanilla sends when the screen opens (`onCraftGuiOpened`). The copy starts empty for every
  new player entity. Shift on the destroy slot clears all 45 slots; dropping from a slot
  sends only the thrown stack, as in vanilla.
- Clicking outside, or on empty panel space in an item tab, throws the held stack.

## Books, command blocks, spectator menu

These use Perlin's form screen for input; the packets match vanilla:

- **Book and quill** (opens on use, as `ItemWritableBook` does on the client): pages
  (256 characters, 50 pages), Done sends `MC|BEdit` only when modified with trailing empty
  pages dropped; signing sends `MC|BSign` with the trimmed title, the author and pages
  converted to text components (Gson escaping). Escape discards.
- **Written books** open on `MC|BOpen`; `change_page` and `run_command` click events work.
- **Command blocks** open on right click in creative when the tile entity is present
  (blocks) and for command block minecarts (metadata 23/24); Done sends `MC|AdvCdm`.
- **Spectator menu**: a hotbar key opens Teleport to Player / Teleport to Team Member;
  players are sorted by UUID (Java signed order), spectators excluded, teams in Java
  `HashMap` order with empty teams hidden; choosing a player sends C18.

## Placement and activation predictions

Rebuilt from the client's own data (`world/movement/java/1.8.9/Interaction.hpp`, `JavaInteraction.cpp`):

- Collision boxes used by `World.canBlockBePlaced` come from the client for every block
  (repeaters, comparators, banners, signs, webs, plates corrected).
- `Material.isReplaceable` / `isSolid`, and the anvil exception for circuits.
- `canPlaceBlockAt` / `canPlaceBlockOnSide` for bushes, dead bushes (sand, clay, dirt), crops
  and stems (farmland), nether wart, lily pads, mushrooms (light < 13 unless on mycelium or
  podzol, using the chunk light), double plants (air above), cactus (no solid neighbour),
  sugar cane (water beside the ground), rails, redstone, plates (fences too), diodes,
  pumpkins, flower pots, cakes, fence gates, carpet, snow layers, signs and banners (no
  cactus neighbour), chests (no double chest), torches, ladders, levers, buttons, tripwire
  hooks, trapdoors and vines.
- `onBlockActivated`: signs activate on the client; command blocks need creative and their
  tile entity; flower pots need their tile entity to be empty.
- `onItemUse`: banners (which are ItemBlocks, so their placement check gates C08), slabs
  (with the entity check), snow layering, signs, skulls, doors (material checks), hoes
  (farmland / coarse dirt predicted), bonemeal and cocoa (predicted pods), flint and steel
  (predicted fire), minecarts, armour stands (entity check), hanging entities, leads on
  every fence, eyes of ender and records. Adventure mode honours `CanPlaceOn`.

## Verification

- New `java189_screens_selftest` (60 checks): NBT and modified UTF-8, book payloads, anvil
  names, beacon buttons, trade parsing and prediction, enchanting checks, the creative
  lists and `ContainerCreative` rules, placement and activation rules.
- All earlier Java self-tests still pass; every changed translation unit compiles (the only
  failures are missing third-party headers in this environment: SDL, stb, OpenSSL httplib).

## Still not identical

- Books, command blocks, the spectator menu and the resource pack prompt use Perlin's form
  screens rather than vanilla's GUIs (the packets are the same).
- The anvil's repair/combine cost is computed by the server only (the client shows the
  server's output and cost); the client-side material count after taking a repaired item is
  corrected by the server's next slot update.
- Liquid ray traces for buckets, glass bottles and lily pads are left to the server.
- Not tested against a live server.
