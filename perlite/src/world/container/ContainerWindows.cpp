#include "world/container/ContainerWindows.hpp"

#include "network/session/Session.hpp"
#include "plugin/PluginEvents.hpp"
#include "server/level/ActorWorlds.hpp"
#include "world/actor/access/Level.hpp"
#include "world/actor/access/Roster.hpp"
#include "world/actor/component/Boat.hpp"
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/Redstone.hpp"
#include "server/level/DroppedItems.hpp"
#include "server/player/PlayerList.hpp"
#include "world/container/Containers.hpp"
#include "world/container/kind/Chest.hpp"
#include "world/container/kind/EnchantingTable.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"

#include <algorithm>

namespace perlin::server {
    ContainerWindows::ContainerWindows(Containers& containers, BlockWorld& blocks,
                                       const BlockRuleTable& rules, const PlayerList& players,
                                       Redstone& redstone, DroppedItems& items, PluginEvents& events,
                                       ActorWorlds& actors)
        : containers(containers), blocks(blocks), rules(rules), players(players), redstone(redstone),
          items(items), events(events), actors(actors) {}

    int ContainerWindows::Viewers(const BlockPos& at) const {
        return static_cast<int>(std::ranges::count_if(players.InGame(), [&](const Session* s) {
            return s->openContainer == at;
        }));
    }

    bool ContainerWindows::Open(Session& by, const BlockPos& at, uint16_t block) {
        const int kind = rules[block].container;
        if (kind == container::None || kind == container::Campfire)
            return false;
        if (events.ContainerOpen(by, at.x, at.y, at.z, BlockRegistry::Instance().Name(block)))
            return true;
        Close(by);
        lastWindow = lastWindow % 99 + 1;
        if (kind == container::EnderChest)
            return OpenEnderChest(by, at, lastWindow);
        return container::Persistent(kind) ? OpenBlock(by, at, kind, lastWindow)
                                           : OpenStation(by, at, kind, lastWindow);
    }

    bool ContainerWindows::OpenBoat(Session& by, uint64_t actorId) {
        auto& world = actors.In(by.DimensionId()).World();
        const auto entity = world.ctx().get<actor::Roster>().find(actorId);
        if (entity == entt::null || !world.all_of<actor::Boat>(entity) || by.Spectator() || by.Visitor())
            return false;
        const auto& storage = world.get<actor::Boat>(entity);
        if (storage.item.find("chest") == std::string::npos)
            return false;
        Close(by);
        lastWindow = lastWindow % 99 + 1;
        auto& inv = by.Inventory();
        inv.containerKind = container::ChestBoat;
        inv.container.assign(storage.slots.begin(), storage.slots.end());
        for (ItemStack& item : inv.container)
            if (!item.Empty() && item.stackId == 0)
                item.stackId = inv.NewStackId();
        by.openBoat = actorId;
        by.OpenWindow(lastWindow, proto::WindowType::ChestBoat, 0, 0, 0, static_cast<int64_t>(actorId));
        by.SendWindowContents(proto::ContainerSlotType::Container, inv.container);
        return true;
    }

    bool ContainerWindows::OpenEnderChest(Session& by, const BlockPos& at, int window) {
        if (LidBlocked(blocks, at))
            return false;
        auto& inv = by.Inventory();
        inv.containerKind = container::EnderChest;
        inv.container.assign(inv.enderChest.begin(), inv.enderChest.end());
        for (ItemStack& item : inv.container)
            if (!item.Empty() && item.stackId == 0)
                item.stackId = inv.NewStackId();
        by.openContainer = at;
        const auto& shape = containers.BehaviourOf(container::EnderChest).shape;
        by.OpenWindow(window, shape.window, at.x, at.y, at.z);
        MoveLid(at, container::EnderChest, true);
        by.SendWindowContents(shape.slotType, inv.container);
        return true;
    }

    // Stations keep nothing: their slots are the player's own.
    bool ContainerWindows::OpenStation(Session& by, const BlockPos& at, int kind, int window) {
        auto& inv = by.Inventory();
        inv.containerKind = kind;
        inv.container.clear();
        if (kind == container::Enchanting) {
            inv.bookshelves = BookshelvesAround(blocks, at);
            inv.enchantOffers.clear();
        }
        by.OpenWindow(window, containers.BehaviourOf(kind).shape.window, at.x, at.y, at.z);
        return true;
    }

    bool ContainerWindows::OpenBlock(Session& by, const BlockPos& at, int kind, int window) {
        BlockContainer* c = containers.At(at);
        if (!c)
            return false;
        const ContainerBehaviour& behaviour = containers.BehaviourOf(kind);
        BlockContainer* other = containers.Partner(*c);
        if ((c->partner && !other) || !behaviour.CanOpen(*c) || (other && !behaviour.CanOpen(*other)))
            return false;
        for (BlockContainer* half : {c, other}) {
            if (!half)
                continue;
            containers.SendActor(by, half->at);
            for (ItemStack& slot : half->slots)
                if (!slot.Empty() && slot.stackId == 0)
                    slot.stackId = containers.stackIds.Next();
        }
        auto& inv = by.Inventory();
        inv.containerKind = kind;
        inv.crafterDisabled = c->crafterDisabled;
        inv.container = containers.View(*c);
        by.openContainer = Containers::WindowOf(*c);
        by.OpenWindow(window, behaviour.shape.window, at.x, at.y, at.z);
        MoveLid(*by.openContainer, kind, true);
        by.SendWindowContents(behaviour.shape.slotType, inv.container);
        behaviour.SendProgress(by, *c);
        return true;
    }

    void ContainerWindows::Sync(Session& by) {
        auto& inv = by.Inventory();
        const auto& shown = inv.container;
        if (inv.containerKind == container::EnderChest) {
            if (shown.size() == inv.enderChest.size())
                std::ranges::copy(shown, inv.enderChest.begin());
            return;
        }
        if (inv.containerKind == container::ChestBoat) {
            if (!by.openBoat)
                return;
            auto& world = actors.In(by.DimensionId()).World();
            const auto entity = world.ctx().get<actor::Roster>().find(*by.openBoat);
            if (entity == entt::null || !world.all_of<actor::Boat>(entity))
                return;
            auto& storage = world.get<actor::Boat>(entity);
            if (shown.size() != storage.slots.size())
                return;
            std::ranges::copy(shown, storage.slots.begin());
            return;
        }
        BlockContainer* c = by.openContainer ? containers.At(*by.openContainer) : nullptr;
        BlockContainer* other = c ? containers.Partner(*c) : nullptr;
        if (!c || (c->partner && !other) ||
            shown.size() != c->slots.size() + (other ? other->slots.size() : 0))
            return;
        if (!c->slots[0].Same(shown[0]))
            containers.BehaviourOf(c->kind).IngredientChanged(*c);
        const auto split = shown.begin() + static_cast<std::ptrdiff_t>(c->slots.size());
        std::copy(shown.begin(), split, c->slots.begin());
        redstone.Notify(c->at);
        if (other) {
            std::copy(split, shown.end(), other->slots.begin());
            redstone.Notify(other->at);
        }
        for (Session* s : players.InGame())
            if (s != &by && s->openContainer == by.openContainer) {
                s->Inventory().container = shown;
                s->SendWindowContents(containers.BehaviourOf(c->kind).shape.slotType, shown);
            }
    }

    void ContainerWindows::Close(Session& by) {
        PlayerInventory& inv = by.Inventory();
        bool gaveBack = false;
        const auto giveBack = [&](ItemStack& slot) {
            if (slot.Empty())
                return;
            ItemStack stack = std::exchange(slot, {});
            stack.count = static_cast<uint16_t>(inv.Give(stack));
            items.SpawnFrom(by, stack);
            gaveBack = true;
        };
        for (ItemStack& slot : inv.craft)
            giveBack(slot);
        giveBack(inv.cursor);
        inv.output = {};
        if (inv.containerKind != container::None)
            Sync(by);
        const int kind = std::exchange(inv.containerKind, container::None);
        const auto at = std::exchange(by.openContainer, std::nullopt);
        by.openBoat.reset();
        inv.crafterDisabled = 0;
        inv.container.clear();
        if (at)
            MoveLid(*at, kind, false);
        by.ClearWindow();
        if (gaveBack)
            by.SendInventory();
    }

    void ContainerWindows::Shut(const BlockPos& at) {
        for (Session* s : players.InGame())
            if (s->openContainer == at) {
                s->CloseWindowFromServer();
                Close(*s);
            }
    }

    void ContainerWindows::Forget(const BlockPos& at) {
        for (Session* s : players.InGame())
            if (s->openContainer == at) {
                auto& inv = s->Inventory();
                if (inv.containerKind == container::EnderChest)
                    Sync(*s);
                inv.containerKind = container::None;
                inv.crafterDisabled = 0;
                inv.container.clear();
                s->openContainer.reset();
                s->CloseWindowFromServer();
            }
    }

    void ContainerWindows::Push(BlockContainer& c, ContainerNews news) {
        const ContainerBehaviour& behaviour = containers.BehaviourOf(c.kind);
        if (news == ContainerNews::Slots) {
            redstone.Notify(c.at);
            if (const auto* other = containers.Partner(c))
                redstone.Notify(other->at);
        }
        const BlockPos window = Containers::WindowOf(c);
        for (Session* s : players.InGame()) {
            if (s->openContainer != window)
                continue;
            if (news == ContainerNews::Slots) {
                auto view = containers.View(c);
                if (view.size() != s->Inventory().container.size())
                    continue;
                s->Inventory().container = std::move(view);
                s->Inventory().crafterDisabled = c.crafterDisabled;
                s->SendWindowContents(behaviour.shape.slotType, s->Inventory().container);
            }
            behaviour.SendProgress(*s, c);
        }
    }

    void ContainerWindows::ToggleCrafterSlot(Session& by, const BlockPos& at, int slot, bool disabled) {
        BlockContainer* c = by.openContainer == at ? containers.At(at) : nullptr;
        if (!c || c->kind != container::Crafter || slot < 0 || slot >= static_cast<int>(c->slots.size()) ||
            by.Spectator() || by.Visitor() || !by.InReach(at.x, at.y, at.z))
            return;
        const auto bit = static_cast<uint16_t>(1u << slot);
        if (!disabled)
            c->crafterDisabled = static_cast<uint16_t>(c->crafterDisabled & ~bit);
        else if (c->slots[static_cast<size_t>(slot)].Empty())
            c->crafterDisabled = static_cast<uint16_t>(c->crafterDisabled | bit);
        for (Session* s : players.In(at.dimension))
            if (s->HasSent(at.Chunk()) || s->openContainer == at)
                containers.SendActor(*s, at);
        Push(*c, ContainerNews::Slots);
    }

    void ContainerWindows::MoveLid(const BlockPos& at, int kind, bool opening) {
        const char* sound = containers.BehaviourOf(kind).LidSound(opening);
        if (!sound)
            return;
        const auto& all = bedrock::Blocks::Get();
        const uint16_t block = blocks.Read(at).value_or(BlockRegistry::kAir);
        BlockContainer* c = containers.At(at);
        const BlockContainer* other = c ? containers.Partner(*c) : nullptr;
        // Every viewer more or less changes what a trapped chest gives, not only the first and last.
        if (all.NameIs(block, "minecraft:trapped_chest")) {
            redstone.Notify(at);
            if (other)
                redstone.Notify(other->at);
        }
        const int viewers = Viewers(at);
        if (viewers != (opening ? 1 : 0))
            return;
        if (c)
            c->lidOpen = opening;
        if (kind == container::Barrel)
            blocks.Write(at, all.With(block, "open_bit", opening));
        for (Session* s : players.In(at.dimension)) {
            if (kind != container::Barrel) {
                s->SendBlockEvent(at.x, at.y, at.z, 1, viewers);
                if (other)
                    s->SendBlockEvent(other->at.x, other->at.y, other->at.z, 1, viewers);
            }
            s->PlaySound(sound, at.x + 0.5, at.y + 0.5, at.z + 0.5);
        }
    }
}
