#include "test_util.hpp"
#include "support/LoopbackClient.hpp"
#include "network/session/Session.hpp"
#include "server/player/component/Effects.hpp"
#include "world/container/ContainerKind.hpp"
#include "world/container/kind/Beacon.hpp"
#include "world/level/block/BlockCatalog.hpp"

#include <filesystem>

using namespace perlin::server;
using namespace perlin::server::testclient;
namespace fs = std::filesystem;
namespace proto = perlin::proto;

namespace {
    constexpr int kSpeed = 1, kHaste = 3, kStrength = 5, kRegeneration = 10;
    constexpr int kPaymentSlot = 27;
    constexpr BlockPos kBeacon{kOverworld, 6, 100, 6};

    using Slot = proto::ContainerSlotType;
    using Type = proto::ItemStackRequestActionsEntryTypeId;
    using Actions = std::vector<proto::ItemStackRequestActionsEntry>;

    uint16_t block(const std::string& name) {
        return BlockCatalog::Instance().DefaultBlock("minecraft:" + name);
    }
    int16_t item(const std::string& name) {
        const auto* found = BlockCatalog::Instance().ItemByName("minecraft:" + name);
        CHECK(found);
        return found ? found->networkId : int16_t{0};
    }
    void ticks(Server& s, int n) {
        while (n-- > 0)
            s.Tick();
    }
    ServerConfig config(const fs::path& dir) {
        ServerConfig c;
        c.gameMode = 0;
        c.generator = "flat";
        c.loopbackOnly = true;
        c.worldStorage = "leveldb";
        c.viewDistance = 2;
        c.dataDir = dir.string();
        c.levelName = "Beacon";
        c.seed = 42;
        c.randomSeed = false;
        return c;
    }
    void layer(Server& s, int depth, const std::string& name) {
        for (int dx = -depth; dx <= depth; ++dx)
            for (int dz = -depth; dz <= depth; ++dz)
                s.blocks.Write(kBeacon.Offset(dx, -depth, dz), block(name));
    }
    int level(Session& who, int effect) {
        const auto& active = who.Get<player::Effects>().active;
        const auto it = active.find(effect);
        return it == active.end() ? 0 : it->second.amplifier + 1;
    }
    int layers(Server& s) {
        const auto* c = s.containers.Find(kBeacon);
        return c ? c->beacon.layers : -1;
    }

    Actions pay(int primary, int secondary) {
        proto::ItemStackRequestActionsEntry payment, destroy;
        payment.typeId = Type::BeaconPayment;
        payment.primaryEffect = primary;
        payment.secondaryEffect = secondary;
        destroy.typeId = Type::Destroy;
        destroy.count = 1;
        destroy.source.slotType.containerId = Slot::BeaconPayment;
        destroy.source.slot = kPaymentSlot;
        return {payment, destroy};
    }
    Actions put(int from, int count) {
        proto::ItemStackRequestActionsEntry place;
        place.typeId = Type::Place;
        place.count = static_cast<uint8_t>(count);
        place.source.slotType.containerId = Slot::HotbarAndInventory;
        place.source.slot = static_cast<uint8_t>(from);
        place.destination.slotType.containerId = Slot::BeaconPayment;
        place.destination.slot = kPaymentSlot;
        return {place};
    }
    bool requests(PlayerInventory& inventory, const Actions& actions) {
        proto::ItemStackRequest request;
        request.requestId = -1;
        request.actions = actions;
        return ApplyStackRequest(inventory, request, false).ok;
    }

    void Prices() {
        CHECK(BeaconBehaviour::Offers(1, kSpeed, 0) && BeaconBehaviour::Offers(1, kHaste, 0));
        CHECK(!BeaconBehaviour::Offers(0, kSpeed, 0) && !BeaconBehaviour::Offers(2, kStrength, 0));
        CHECK(!BeaconBehaviour::Offers(3, kSpeed, kSpeed) && !BeaconBehaviour::Offers(4, 0, kRegeneration));
        CHECK(BeaconBehaviour::Offers(4, kSpeed, kSpeed) &&
              BeaconBehaviour::Offers(4, kSpeed, kRegeneration));
        CHECK(!BeaconBehaviour::Offers(4, kSpeed, kHaste) && !BeaconBehaviour::Offers(4, 2, 0));

        PlayerInventory inventory;
        inventory.containerKind = container::Beacon;
        inventory.beaconLayers = 1;
        inventory.main[0] = inventory.MakeStack(item("iron_ingot"), 5);
        inventory.main[1] = inventory.MakeStack(item("dirt"), 1);
        CHECK(!requests(inventory, pay(kSpeed, 0)));
        CHECK(!requests(inventory, put(1, 1)) && !requests(inventory, put(0, 2)));
        CHECK(requests(inventory, put(0, 1)) && inventory.main[0].count == 4);
        CHECK(!requests(inventory, put(0, 1)));
        CHECK(!requests(inventory, pay(kStrength, 0)) && !inventory.craft[kPaymentSlot].Empty());
        CHECK(requests(inventory, pay(kSpeed, 0)) && inventory.craft[kPaymentSlot].Empty());
        CHECK(!requests(inventory, pay(kSpeed, 0)));
    }
}

int main() {
    const auto dir = fs::temp_directory_path() / "perlite_beacon";
    fs::remove_all(dir);
    fs::create_directories(dir);
    {
        Server s(config(dir));
        std::string error;
        CHECK(s.Start(error));
        Prices();
        Client client(s, "Beacon");
        Join(client, 2);
        client.Send(proto::SetLocalPlayerAsInitializedPacket{});
        client.Settle(10);
        auto* player = s.players.FindByName("Beacon");
        CHECK(player && player->InGame());
        if (!player)
            return 1;
        for (const int x : {0, 1})
            for (const int z : {0, 1})
                s.dimensions.World(kOverworld).Load({x, z});
        ticks(s, 2);
        player->Teleport(6.5, 101.62, 4.5);

        s.blocks.Write(kBeacon, block("beacon"));
        layer(s, 1, "iron_block");
        ticks(s, 81);
        CHECK(layers(s) == 1);
        CHECK(level(*player, kSpeed) == 0);

        CHECK(s.blockUse.Use(*player, kBeacon));
        CHECK(player->Inventory().containerKind == container::Beacon);
        CHECK(s.windows.BeaconLayers(*player) == 1);
        s.windows.SetBeacon(*player, kSpeed, 0);
        s.windows.Close(*player);
        ticks(s, 81);
        CHECK(level(*player, kSpeed) == 1);

        layer(s, 2, "gold_block");
        layer(s, 3, "diamond_block");
        layer(s, 4, "netherite_block");
        CHECK(s.blockUse.Use(*player, kBeacon));
        s.windows.SetBeacon(*player, kSpeed, kSpeed);
        s.windows.Close(*player);
        ticks(s, 81);
        CHECK(layers(s) == 4);
        CHECK(level(*player, kSpeed) == 2);

        // Stone shuts out the light, glass and bedrock let it through.
        const auto givesAgain = [&] {
            player->Get<player::Effects>().active.clear();
            ticks(s, 81);
            return level(*player, kSpeed) == 2;
        };
        s.blocks.Write(kBeacon.Up(5), block("stone"));
        CHECK(!givesAgain());
        s.blocks.Write(kBeacon.Up(5), block("glass"));
        CHECK(givesAgain());
        s.blocks.Write(kBeacon.Up(5), block("bedrock"));
        CHECK(givesAgain());

        s.blocks.Write(kBeacon.Offset(1, -1, 1), block("dirt"));
        ticks(s, 81);
        CHECK(layers(s) == 0);
        CHECK(!givesAgain());
        s.blocks.Write(kBeacon.Offset(1, -1, 1), block("emerald_block"));
        client.endpoint->Close();
        ticks(s, 2);
        s.Stop();
    }
    {
        Server s(config(dir));
        std::string error;
        CHECK(s.Start(error));
        s.dimensions.World(kOverworld).Load({0, 0});
        ticks(s, 4);
        const auto* saved = s.containers.Find(kBeacon);
        CHECK(saved && saved->beacon.primary == kSpeed && saved->beacon.secondary == kSpeed);
        s.Stop();
    }
    fs::remove_all(dir);
    if (g_failed)
        return 1;
    std::printf("server_beacon_test: ok\n");
    return 0;
}
