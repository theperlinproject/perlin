// What a changed block does to the ones beside it: fire that loses its footing or is hit, portals whose
// frame breaks, and sponges that meet water.
#include "test_util.hpp"

#include "network/session/Session.hpp"
#include "support/LoopbackClient.hpp"
#include "world/level/block/BlockCatalog.hpp"

#include <filesystem>
#include <string>

using namespace perlin::server;
using namespace perlin::server::testclient;
using perlin::BlockRegistry;
using perlin::StateValue;
namespace fs = std::filesystem;

namespace {
    uint16_t block(const std::string& name) {
        return BlockCatalog::Instance().DefaultBlock("minecraft:" + name);
    }
    struct Area {
        Server& s;

        void Set(int x, int y, int z, const std::string& name) const {
            s.blocks.Write({0, x, y, z}, name.empty() ? BlockRegistry::kAir : block(name));
        }
        std::string At(int x, int y, int z) const {
            return BlockRegistry::Instance().Name(s.dimensions.BlockAt({0, x, y, z}));
        }
        // An obsidian frame along x around a 2x3 opening with its low corner there.
        void Frame(int x, int y, int z) const {
            for (int w = -1; w <= 2; w++)
                for (int h = -1; h <= 3; h++)
                    if (w == -1 || w == 2 || h == -1 || h == 3)
                        Set(x + w, y + h, z, "obsidian");
        }
        int Count(const std::string& name) const {
            int n = 0;
            for (int x = 0; x < 32; x++)
                for (int y = 80; y < 112; y++)
                    for (int z = 0; z < 16; z++)
                        n += At(x, y, z) == "minecraft:" + name;
            return n;
        }
    };

    void fire(Server& s, Client& client, Session& who, const Area& area) {
        area.Set(4, 90, 4, "stone");
        CHECK(s.fire.Light({0, 4, 91, 4}));
        CHECK(area.At(4, 91, 4) == "minecraft:fire");
        area.Set(4, 90, 4, "");
        CHECK(area.At(4, 91, 4) == "minecraft:air");

        // Fuel beside it holds it up as well.
        area.Set(6, 91, 4, "oak_planks");
        CHECK(s.fire.Light({0, 5, 91, 4}));
        area.Set(6, 91, 4, "");
        CHECK(area.At(5, 91, 4) == "minecraft:air");
        CHECK(!s.fire.Light({0, 5, 91, 4}));

        area.Set(4, 90, 4, "soul_sand");
        CHECK(s.fire.Light({0, 4, 91, 4}));
        CHECK(area.At(4, 91, 4) == "minecraft:soul_fire");
        area.Set(4, 90, 4, "stone");
        CHECK(area.At(4, 91, 4) == "minecraft:air");

        // A hit puts the fire out and leaves the block behind it, in creative too.
        uint64_t tick = 1;
        for (const int mode : {0, 1}) {
            who.SetGameMode(mode);
            who.Teleport(4.5, 92.62, 6.5);
            client.Settle(4);
            CHECK(s.fire.Light({0, 4, 91, 4}));
            proto::PlayerAuthInputPacket input;
            input.position = {4.5f, 92.62f, 6.5f};
            input.tick = tick++;
            input.inputData = {proto::InputData::BlockAction};
            input.blockAction = std::vector<proto::PlayerAuthInputPacketBlockActionEntry>{
                {proto::Action::StartBreak, {4, 90, 4}, 1}, {proto::Action::AbortBreak, {4, 90, 4}, 1}};
            client.Send(input);
            client.Settle(2);
            CHECK(area.At(4, 91, 4) == "minecraft:air");
            CHECK(area.At(4, 90, 4) == "minecraft:stone");
        }
        who.SetGameMode(0);
        area.Set(4, 90, 4, "");
    }

    void portals(Server& s, const Area& area) {
        area.Frame(8, 96, 8);
        CHECK(s.portals.Light({0, 8, 96, 8}));
        CHECK(area.Count("portal") == 6);
        CHECK(!s.portals.Light({0, 8, 96, 8}));

        // Obsidian that only leans on the surface is no part of the frame, and neither is a corner.
        area.Set(8, 97, 9, "obsidian");
        area.Set(8, 97, 9, "");
        area.Set(7, 95, 8, "");
        CHECK(area.Count("portal") == 6);

        // However a side goes, the whole portal goes with it.
        area.Set(10, 97, 8, "stone");
        CHECK(area.Count("portal") == 0);

        area.Frame(8, 96, 8);
        area.Set(8, 96, 8, "fire");
        CHECK(area.Count("portal") == 6);
        area.Set(9, 98, 8, "water");
        CHECK(area.Count("portal") == 0);
        for (int x = 7; x <= 10; x++)
            for (int y = 95; y <= 99; y++)
                area.Set(x, y, 8, "");
    }

    void sponges(const Area& area) {
        // A channel of water in stone, longer than a sponge reaches.
        for (int x = 2; x <= 14; x++)
            for (int y = 103; y <= 105; y++)
                for (int z = 3; z <= 5; z++)
                    area.Set(x, y, z, "stone");
        for (int x = 4; x <= 13; x++)
            area.Set(x, 104, 4, "water");
        area.Set(3, 104, 4, "sponge");
        CHECK(area.At(3, 104, 4) == "minecraft:wet_sponge");
        for (int x = 4; x <= 10; x++)
            CHECK(area.At(x, 104, 4) == "minecraft:air");
        CHECK(area.At(11, 104, 4).ends_with("water"));

        // It stays dry until water comes, and a wet one takes no more.
        for (int x = 4; x <= 13; x++)
            area.Set(x, 104, 4, "");
        area.Set(3, 104, 4, "sponge");
        CHECK(area.At(3, 104, 4) == "minecraft:sponge");
        area.Set(4, 104, 4, "water");
        CHECK(area.At(3, 104, 4) == "minecraft:wet_sponge");
        CHECK(area.At(4, 104, 4) == "minecraft:air");
        area.Set(4, 104, 4, "water");
        CHECK(area.At(4, 104, 4).ends_with("water"));
    }

    void spongeInNether(Server& s) {
        s.dimensions.World(kNether).Load({0, 0});
        const BlockPos at{kNether, 4, 64, 4};
        s.blocks.Write(at, block("wet_sponge"));
        CHECK(s.blocks.Read(at) == block("sponge"));
    }
}

int main() {
    const auto dir = fs::temp_directory_path() / "perlite_block_reactions";
    fs::remove_all(dir);
    fs::create_directories(dir);
    {
        ServerConfig config;
        config.gameMode = 0;
        config.generator = "flat";
        config.loopbackOnly = true;
        config.viewDistance = 2;
        config.dataDir = dir.string();
        config.levelName = "Reactions";
        config.seed = 42;
        config.randomSeed = false;
        Server s(config);
        std::string error;
        CHECK(s.Start(error));
        Client client(s, "Reactions");
        Join(client, 2);
        client.Send(proto::SetLocalPlayerAsInitializedPacket{});
        client.Settle(10);
        auto* player = s.players.FindByName("Reactions");
        CHECK(player && player->InGame());
        if (!player)
            return 1;
        s.dimensions.World(kOverworld).Load({0, 0});
        s.dimensions.World(kOverworld).Load({1, 0});
        const Area area{s};
        fire(s, client, *player, area);
        portals(s, area);
        sponges(area);
        spongeInNether(s);
    }
    fs::remove_all(dir);
    if (g_failed)
        return 1;
    std::printf("server_block_reactions_test: ok\n");
    return 0;
}
