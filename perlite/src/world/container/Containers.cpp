#include "world/container/Containers.hpp"

#include "network/session/Session.hpp"
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/BlockUpdates.hpp"
#include "server/blocks/Redstone.hpp"
#include "server/level/DroppedItems.hpp"
#include "server/player/PlayerList.hpp"
#include "world/container/ContainerWindows.hpp"
#include "world/inventory/ItemNbt.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"
#include "world/level/storage/WorldStorage.hpp"

#include <algorithm>
#include <map>

namespace perlin::server {
    Containers::Containers(BlockWorld& blocks, const BlockRuleTable& rules, BlockUpdates& updates,
                           const PlayerList& players, Redstone& redstone, DroppedItems& items,
                           ContainerWindows& windows)
        : blocks(blocks), rules(rules), updates(updates), players(players), redstone(redstone), items(items),
          windows(windows) {}

    void Containers::Use(int kind, std::unique_ptr<ContainerBehaviour> behaviour) {
        behaviours[static_cast<size_t>(kind)] = std::move(behaviour);
    }

    BlockContainer& Containers::Create(const BlockPos& at, int kind) {
        BlockContainer& c = containers[at];
        c.at = at;
        c.kind = kind;
        c.slots.resize(static_cast<size_t>(BehaviourOf(kind).shape.slots));
        chunksWithActors.insert(KeyOf(at));
        return c;
    }

    BlockContainer* Containers::At(const BlockPos& at) {
        const auto block = blocks.Read(at);
        const int kind = block ? rules[*block].container : container::None;
        if (!container::Persistent(kind))
            return nullptr;
        const auto it = containers.find(at);
        if (it == containers.end())
            return &Create(at, kind);
        return it->second.kind == kind ? &it->second : nullptr;
    }

    const BlockContainer* Containers::Find(const BlockPos& at) const {
        const auto it = containers.find(at);
        return it == containers.end() ? nullptr : &it->second;
    }

    BlockContainer* Containers::Partner(const BlockContainer& c) {
        const auto it = c.partner ? containers.find(*c.partner) : containers.end();
        if (it == containers.end() || it->second.partner != c.at || it->second.leads == c.leads ||
            !blocks.Read(it->second.at) || !blocks.Read(c.at))
            return nullptr;
        return &it->second;
    }

    BlockPos Containers::WindowOf(const BlockContainer& c) {
        return c.partner && !c.leads ? *c.partner : c.at;
    }

    std::vector<ItemStack> Containers::View(const BlockContainer& c) {
        const BlockContainer* other = Partner(c);
        if (!other)
            return c.slots;
        std::vector<ItemStack> slots = c.leads ? c.slots : other->slots;
        const auto& rest = c.leads ? other->slots : c.slots;
        slots.insert(slots.end(), rest.begin(), rest.end());
        return slots;
    }

    // A replaced block keeps nothing of the inventory it had, whatever replaced it.
    void Containers::OnBlockChanged(const BlockChange& change) {
        if (change.before == change.after)
            return;
        if (!bedColors.empty() && bedColors.contains(change.at) &&
            !bedrock::Blocks::Get().SameKind(change.before, change.after)) {
            bedColors.erase(change.at);
            chunksWithActors.insert(KeyOf(change.at));
        }
        const int before = rules[change.before].container, after = rules[change.after].container;
        const bool colours = before == container::Chest || before == container::Shulker;
        if (before == after && !(colours && !bedrock::Blocks::Get().SameKind(change.before, change.after)))
            return;
        if (container::Persistent(before) || before == container::EnderChest)
            Break(change.at);
        if (container::Automation(after) || after == container::Shulker || after == container::Beacon)
            At(change.at);
        if (after == container::Chest)
            PairChest(change.at, change.after);
    }

    // A chest joins a single one beside it that looks the same way.
    void Containers::PairChest(const BlockPos& at, uint16_t block) {
        BlockContainer* c = At(at);
        const std::string* facing = bedrock::Blocks::Get().Text(block, "minecraft:cardinal_direction");
        if (!c || c->partner || !facing)
            return;
        // Towards the half that does not lead.
        const std::array<int, 3> right = *facing == "north"   ? std::array{-1, 0, 0}
                                         : *facing == "south" ? std::array{1, 0, 0}
                                         : *facing == "east"  ? std::array{0, 0, -1}
                                                              : std::array{0, 0, 1};
        for (const int side : {1, -1}) {
            const BlockPos beside = at.Offset(right, side);
            BlockContainer* other = blocks.Read(beside) == block ? At(beside) : nullptr;
            if (!other || other->partner)
                continue;
            windows.Shut(at);
            windows.Shut(beside);
            c->partner = beside;
            other->partner = at;
            c->leads = side == -1;
            other->leads = !c->leads;
            for (const BlockPos& half : {at, beside}) {
                chunksWithActors.insert(KeyOf(half));
                updates.Add(half, block);
                redstone.Notify(half);
            }
            return;
        }
    }

    void Containers::Break(const BlockPos& at) {
        const auto it = containers.find(at);
        windows.Forget(at);
        if (it == containers.end())
            return;
        BlockContainer& c = it->second;
        if (c.partner) {
            windows.Forget(*c.partner);
            // The other half may be in a chunk that is not loaded.
            const auto other = containers.find(*c.partner);
            if (other != containers.end() && other->second.partner == at) {
                other->second.partner.reset();
                other->second.leads = false;
                chunksWithActors.insert(KeyOf(other->first));
                if (const auto block = blocks.Read(other->first))
                    updates.Add(other->first, *block);
                redstone.Notify(other->first);
            }
        }
        // What is in a shulker box travels in the dropped box.
        if (c.kind != container::Shulker)
            for (const ItemStack& stack : c.slots)
                items.Spawn(stack, {at.dimension, at.x + 0.5, at.y + 0.5, at.z + 0.5, 0.0, 0.15, 0.0});
        chunksWithActors.insert(KeyOf(at));
        containers.erase(it);
    }

    void Containers::Tick() {
        for (auto& [at, c] : containers)
            if (container::Progresses(c.kind) && blocks.Read(at))
                if (const ContainerNews news = BehaviourOf(c.kind).Tick(c); news != ContainerNews::None)
                    windows.Push(c, news);
    }

    void Containers::TickMachines() {
        // Taken first: a machine can add containers while it runs.
        std::vector<BlockPos> machines;
        for (auto& [at, c] : containers)
            if (container::Automation(c.kind) && blocks.Read(at)) {
                machines.push_back(at);
                c.transferCooldown = std::max(0, c.transferCooldown - 1);
            }
        std::ranges::sort(machines);
        for (const BlockPos& at : machines) {
            const auto block = blocks.Read(at);
            if (BlockContainer* c = At(at))
                BehaviourOf(c->kind).Run(*c, *block, redstone.Power(at) > 0);
        }
        items.EndCollecting();
        for (const BlockPos& at : std::exchange(changed, {}))
            if (BlockContainer* c = At(at))
                windows.Push(*c, ContainerNews::Slots);
    }

    void Containers::Unpack(const BlockPos& at, const ItemStack& box, int face) {
        const auto block = blocks.Read(at);
        BlockContainer* c = block && rules[*block].container == container::Shulker ? At(at) : nullptr;
        if (!c)
            return;
        c->facing = std::clamp(face, 0, 5);
        c->boxItem = box;
        c->boxItem.count = 1;
        c->boxItem.stackId = 0;
        nbt::Value extra;
        if (nbt::Read(box.extraNbt, nbt::Encoding::LittleEndian, extra) && extra.type == nbt::Compound) {
            ItemListFromNbt(extra.Find("Items"), nullptr, c->slots);
            std::erase_if(extra.compound, [](const nbt::Value::Entry& entry) {
                return entry.first == "Items";
            });
            c->boxItem.extraNbt.clear();
            if (!extra.compound.empty())
                nbt::Write(extra, nbt::Encoding::LittleEndian, c->boxItem.extraNbt);
        }
        redstone.Notify(at);
    }

    bool Containers::DropPacked(const BlockPos& at, uint16_t block, bool evenEmpty) {
        if (rules[block].container != container::Shulker)
            return false;
        const auto* item = BlockCatalog::Instance().ItemByName(BlockRegistry::Instance().Name(block));
        const BlockContainer* c = Find(at);
        const bool filled = c && !std::ranges::all_of(c->slots, &ItemStack::Empty);
        if (!item || (!filled && !evenEmpty))
            return true;
        ItemStack drop = c ? c->boxItem : ItemStack{};
        drop.networkId = item->networkId;
        drop.count = 1;
        drop.stackId = 0;
        nbt::Value extra;
        if (!nbt::Read(drop.extraNbt, nbt::Encoding::LittleEndian, extra) || extra.type != nbt::Compound)
            extra = nbt::Value::Make(nbt::Compound);
        std::erase_if(extra.compound, [](const nbt::Value::Entry& entry) {
            return entry.first == "Items";
        });
        if (filled)
            extra.Set("Items", ItemListToNbt(c->slots));
        drop.extraNbt.clear();
        if (!extra.compound.empty())
            nbt::Write(extra, nbt::Encoding::LittleEndian, drop.extraNbt);
        items.Spawn(drop, {at.dimension, at.x + 0.5, at.y + 0.5, at.z + 0.5, 0.0, 0.15, 0.0});
        return true;
    }

    std::optional<int> Containers::Reading(const BlockPos& at) {
        const auto block = blocks.Read(at);
        const int kind = block ? rules[*block].container : container::None;
        if (!container::Persistent(kind) || kind == container::Campfire || kind == container::Beacon)
            return std::nullopt;
        const BlockContainer* c = Find(at);
        if (!c)
            return 0;
        const ContainerBehaviour& behaviour = BehaviourOf(c->kind);
        const BlockContainer* other = Partner(*c);
        if (!other)
            return behaviour.Reading(*c);
        BlockContainer both;
        both.slots = View(*c);
        return behaviour.Reading(both);
    }

    void Containers::SetBedColor(const BlockPos& at, uint8_t color) {
        bedColors[at] = color & 15;
        chunksWithActors.insert(KeyOf(at));
    }

    uint8_t Containers::BedColor(const BlockPos& at) const {
        const auto it = bedColors.find(at);
        return it == bedColors.end() ? 14 : it->second;
    }

    void Containers::SendActor(Session& to, const BlockPos& at) const {
        if (const auto it = bedColors.find(at); it != bedColors.end()) {
            nbt::Writer w(nbt::Encoding::Network);
            w.BeginRoot();
            w.PutString("id", "Bed");
            w.PutInt("x", at.x);
            w.PutInt("y", at.y);
            w.PutInt("z", at.z);
            w.PutByte("isMovable", 1);
            w.PutByte("color", it->second);
            w.EndCompound();
            proto::BlockEntityDataPacket packet;
            packet.position = {at.x, at.y, at.z};
            packet.nbt.bytes = std::move(w.Bytes());
            to.Send(packet);
            return;
        }
        const BlockContainer* c = Find(at);
        if (!c)
            return;
        nbt::Writer w(nbt::Encoding::Network);
        w.BeginRoot();
        w.PutString("id", BehaviourOf(c->kind).shape.actorId);
        w.PutInt("x", at.x);
        w.PutInt("y", at.y);
        w.PutInt("z", at.z);
        w.PutByte("isMovable", 1);
        w.PutByte("Findable", 0);
        if (!BehaviourOf(c->kind).WriteActor(w, *c))
            return;
        w.EndCompound();
        proto::BlockEntityDataPacket packet;
        packet.position = {at.x, at.y, at.z};
        packet.nbt.bytes = std::move(w.Bytes());
        to.Send(packet);
    }

    void Containers::SendActors(Session& to, ChunkPos chunk) const {
        if (!chunksWithActors.contains({to.DimensionId(), chunk.x, chunk.z}))
            return;
        for (const auto& [at, color] : bedColors)
            if (at.dimension == to.DimensionId() && at.Chunk() == chunk)
                SendActor(to, at);
        for (const auto& [at, c] : containers)
            if (at.dimension == to.DimensionId() && at.Chunk() == chunk &&
                (c.kind != container::Chest || c.partner))
                SendActor(to, at);
    }
}
