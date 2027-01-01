#include <cmath>
#include "test_auth.hpp"
#include "test_util.hpp"

#include "network/bedrock/BatchCodec.hpp"
#include "server/Server.hpp"
#include "util/LevelDat.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/storage/WorldStorage.hpp"

#include "protocol/Packets.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <thread>

using namespace perlin::server;
using perlin::kCells;
using perlin::DimensionRange;
using perlin::RangeOf;
using perlin::CellIndex;
using perlin::SectionBlocks;
using perlin::BlockRegistry;
using perlin::BatchCodec;
namespace net = perlin::net;
namespace proto = perlin::proto;
namespace fs = std::filesystem;

namespace {
    class Client {
    public:
        Client(Server& server, const std::string& name)
            : server(server), endpoint(server.Loopback().Connect()), account(name, "") {}

        template <class P> void Send(const P& packet) {
            std::vector<uint8_t> body;
            net::EncodeChecked(packet, body);
            std::vector<uint8_t> content;
            BatchCodec::AppendPacket(content, P::kId, body);
            const std::vector<uint8_t> wire = codec.Seal(content);
            endpoint->Send(wire.data(), wire.size());
        }

        void Settle(int ticks = 4) {
            for (int i = 0; i < ticks; i++) {
                server.Tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            std::vector<uint8_t> wire;
            while (endpoint->Receive(wire)) {
                const auto offset = codec.Open(wire, nullptr);
                if (!offset)
                    continue;
                BatchCodec::Split(std::span<const uint8_t>(wire).subspan(*offset),
                                  [&](uint32_t id, std::span<const uint8_t> body) {
                                      if (id == proto::NetworkSettingsPacket::kId)
                                          codec.EnableCompression(1);
                                      if (id == proto::StartGamePacket::kId) {
                                          proto::StartGamePacket g;
                                          net::ReadStream s(body.data(), body.size());
                                          if (Read(s, g) && s.ok)
                                              start = g;
                                      }
                                  });
            }
        }

        void Join() {
            proto::RequestNetworkSettingsPacket req;
            req.clientProtocol = perlin::kBedrockProtocol;
            Send(req);
            Settle();
            proto::LoginPacket login;
            login.protocolVersion = perlin::kBedrockProtocol;
            login.tokens.identity = account.Identity(account.Chain(false), 2);
            login.tokens.client = account.ClientToken();
            Send(login);
            Settle();
            proto::ResourcePackClientResponsePacket have;
            have.responseStatus = proto::ResourcePackClientResponsePacketResponseStatus::HaveAllPacks;
            Send(have);
            Settle();
            proto::ResourcePackClientResponsePacket done;
            done.responseStatus = proto::ResourcePackClientResponsePacketResponseStatus::Completed;
            Send(done);
            Settle();
            proto::RequestChunkRadiusPacket radius;
            radius.chunkRadius = 2;
            radius.maxRadius = 2;
            Send(radius);
            Settle(20);
            Send(proto::SetLocalPlayerAsInitializedPacket{});
            Settle();
        }

        void Leave() {
            endpoint->Close();
            Settle();
        }

        Server& server;
        std::shared_ptr<LoopbackListener::Endpoint> endpoint;
        testauth::Account account;
        BatchCodec codec;
        std::optional<proto::StartGamePacket> start;
    };

    ServerConfig Config(const fs::path& dir) {
        ServerConfig config;
        config.dataDir = dir.string();
        config.levelName = "Storage Test";
        config.generator = "flat";
        config.loopbackOnly = true;
        config.worldStorage = "leveldb";
        config.seed = 424242;
        config.randomSeed = false;
        config.gameMode = 0;
        return config;
    }

    void RoundTripSections() {
        BlockRegistry& registry = BlockRegistry::Instance();
        const uint16_t stone = registry.Intern("minecraft:stone");
        const uint16_t log = registry.Intern("minecraft:oak_log", {{"pillar_axis", std::string("x")}});
        const uint16_t slab = registry.Intern(
            "minecraft:oak_slab", {{"minecraft:vertical_half", std::string("top")}, {"top_slot_bit", true}});
        ChunkColumn column;
        column.FillSection(4, stone);
        column.Set(3, 0, 7, log);
        column.Set(15, 15, 15, slab);
        column.Set(0, -64, 0, stone);
        std::string encoded;
        WorldStorage::EncodeSubChunk(column, 4, 0, encoded);
        SectionBlocks blocks;
        CHECK(WorldStorage::DecodeSubChunk(encoded, blocks));
        CHECK(blocks.Block(CellIndex(3, 0, 7)) == log);
        CHECK(blocks.Block(CellIndex(15, 15, 15)) == slab);
        CHECK(blocks.Block(CellIndex(1, 1, 1)) == stone);
        WorldStorage::EncodeSubChunk(column, 5, 1, encoded);
        CHECK(WorldStorage::DecodeSubChunk(encoded, blocks));
        CHECK(blocks.Uniform() && blocks.uniform == BlockRegistry::kAir);
        CHECK(encoded[0] == 9 && encoded[2] == 1);

        // The height map starts the biome record, x first.
        column.Set(9, 200, 2, log);
        const std::string biomes = WorldStorage::EncodeBiomeData(kOverworld, column);
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++) {
                const int top = x == 9 && z == 2 ? 200 : 15;
                const size_t at = static_cast<size_t>(x * 16 + z) * 2;
                const int height = static_cast<uint8_t>(biomes[at]) | static_cast<uint8_t>(biomes[at + 1])
                                                                          << 8;
                CHECK(height == top + 1 - perlin::kMinY);
            }

        LevelInfo info;
        info.name = "Round Trip";
        info.seed = 0xFEEDFACECAFEBEEFull;
        info.spawnX = -12;
        info.spawnY = 70;
        info.spawnZ = 99;
        info.time = 13000;
        info.perliteGenerator = "bedrock";
        info.boolRules = {{"dodaylightcycle", false}};
        info.intRules = {{"randomtickspeed", 7}};
        LevelInfo back;
        WorldStorage::ReadLevelTags(WorldStorage::LevelTags(info), back);
        CHECK(back.name == info.name && back.seed == info.seed && back.spawnX == -12 && back.spawnZ == 99 &&
              back.time == 13000);
        CHECK(back.perliteGenerator == "bedrock");
        bool cycle = true;
        for (const auto& [k, v] : back.boolRules)
            if (k == "dodaylightcycle")
                cycle = v;
        CHECK(!cycle);
    }
}

// A nether chunk keeps its 3D biomes through the disk (it was coming back as plains, with overworld fog).
static void NetherBiomes(const fs::path& dir) {
    WorldStorage storage;
    std::string error;
    CHECK(storage.Open((dir / "biomes").string(), error));
    CHECK(storage.BindCustomDimension("owner:test:realm"));
    CHECK(!storage.BindCustomDimension("owner:test:different"));
    ChunkColumn custom;
    custom.Set(2, 20, 2, BlockRegistry::Instance().Intern("test:forge"));
    storage.SaveChunk(kCustom, {3, 4}, custom);
    CHECK(storage.Flush());
    storage.Close();
    CHECK(storage.Open((dir / "biomes").string(), error));
    CHECK(storage.BindCustomDimension("owner:test:realm"));
    CHECK(!storage.BindCustomDimension("other:test:realm"));
    ChunkColumn restored;
    CHECK(storage.LoadChunk(kCustom, {3, 4}, restored));
    CHECK(BlockRegistry::Instance().Name(restored.Get(2, 20, 2)) == "test:forge");
    CHECK(!storage.LoadChunk(kOverworld, {3, 4}, restored));
    ChunkColumn c;
    c.FillSection(RangeOf(kNether).FirstSection(),
                  BlockCatalog::Instance().DefaultBlock("minecraft:netherrack"));
    const DimensionRange nether = RangeOf(kNether);
    for (int s = 0; s < nether.SectionCount(); s++)
        c.FillBlockBiomes(nether.FirstSection() + s, 8);
    std::array<uint8_t, kCells> mixed;
    mixed.fill(8);
    mixed[static_cast<size_t>(CellIndex(5, 4, 9))] = 178;
    c.SetBlockBiomes(nether.FirstSection() + 2, mixed.data());
    storage.SaveChunk(kNether, {3, 4}, c);
    CHECK(storage.Flush());
    ChunkColumn back;
    CHECK(storage.LoadChunk(kNether, {3, 4}, back));
    CHECK(back.BlockNetBiome(0, 0, 0) == 8 && back.BlockNetBiome(15, 80, 15) == 8);
    CHECK(back.BlockNetBiome(5, 36, 9) == 178 && back.BlockNetBiome(5, 36, 8) == 8);
    CHECK(back.NetBiome(5, 5) == 8);
    storage.Close();
}

// Saves are seen at once, and the last of many saves of one chunk is the one on the disk.
static void QueuedSaves(const fs::path& dir) {
    WorldStorage storage;
    std::string error;
    CHECK(storage.Open((dir / "queued").string(), error));
    namespace nbt = perlin::nbt;
    nbt::Value player = nbt::Value::Make(nbt::Compound);
    player.SetInt("Level", 7);
    storage.SavePlayer("steve", player);
    nbt::Value loaded;
    CHECK(storage.LoadPlayer("steve", loaded) && loaded.Int("Level") == 7);

    constexpr int kSaves = 300;
    const auto mark = [](int i) {
        return BlockRegistry::Instance().Intern("test:save_" + std::to_string(i));
    };
    for (int i = 0; i < kSaves; ++i) {
        auto column = std::make_shared<ChunkColumn>();
        column->Set(1, 10, 1, mark(i));
        storage.QueueChunk(kOverworld, {5, 6}, std::move(column));
        ChunkColumn seen;
        CHECK(storage.LoadChunk(kOverworld, {5, 6}, seen) && seen.Get(1, 10, 1) == mark(i));
    }
    storage.Close();
    CHECK(storage.Open((dir / "queued").string(), error));
    ChunkColumn last;
    CHECK(storage.LoadChunk(kOverworld, {5, 6}, last) && last.Get(1, 10, 1) == mark(kSaves - 1));
    CHECK(storage.LoadPlayer("steve", loaded) && loaded.Int("Level") == 7);
}

// The player of a world from the game itself, with the values of a save of 1.26.52.
static void OwnerOfAGameWorld() {
    namespace nbt = perlin::nbt;
    const auto item = [](const char* name) {
        nbt::Value tag = nbt::Value::Make(nbt::Compound);
        tag.SetString("Name", name);
        tag.SetByte("Count", *name ? 1 : 0);
        return tag;
    };
    nbt::Value owner = nbt::Value::Make(nbt::Compound);
    nbt::Value pos = nbt::Value::Make(nbt::List), armor = pos, attributes = pos;
    for (const double at : {-21.0359, -58.38, 56.9229}) {
        nbt::Value number = nbt::Value::Make(nbt::Float);
        number.real = at;
        pos.list.push_back(number);
    }
    for (const char* name : {"", "minecraft:elytra", "minecraft:iron_leggings", "", ""})
        armor.list.push_back(item(name));
    for (const auto& [name, value] : {std::pair{"minecraft:player.hunger", 17.0f},
                                      {"minecraft:player.saturation", 1.0f},
                                      {"minecraft:player.exhaustion", 1.6097f},
                                      {"minecraft:health", 9.0f}}) {
        nbt::Value attribute = nbt::Value::Make(nbt::Compound);
        attribute.SetString("Name", name);
        attribute.SetFloat("Current", value);
        attributes.list.push_back(attribute);
    }
    owner.Set("Pos", pos);
    owner.Set("Armor", armor);
    owner.Set("Attributes", attributes);
    for (const char* axis : {"SpawnX", "SpawnY", "SpawnZ"})
        owner.SetInt(axis, INT32_MIN);
    nbt::Value slept = owner;
    slept.SetInt("SpawnY", 70);

    WorldStorage::ConvertGameOwner(owner);
    CHECK(std::abs(owner.Find("Pos")->list[1].real + 60.0) < 0.001);
    CHECK(!owner.Find("SpawnX") && !owner.Find("SpawnY") && !owner.Find("SpawnZ"));
    CHECK(owner.Find("Armor")->list[2].Int("Slot", -1) == 2);
    CHECK(owner.Int("Food") == 17 && owner.Real("Health") == 9.0);
    CHECK(owner.Real("Saturation") == 1.0 && std::abs(owner.Real("Exhaustion") - 1.6097) < 0.001);
    WorldStorage::ConvertGameOwner(slept);
    CHECK(slept.Int("SpawnY") == 70);
}

// A phone may end a paused game at any time, so the pause saves the world.
static void PauseSaves(const fs::path& dir) {
    ServerConfig made = Config(dir);
    made.worldFolder = "Paused";
    std::string error;
    Server server(made);
    CHECK(server.Start(error));
    const uint16_t gold = BlockCatalog::Instance().DefaultBlock("minecraft:gold_block");
    server.dimensions.World(kOverworld).Load({0, 0});
    Client steve(server, "Steve");
    steve.Join();
    server.blocks.Write({kOverworld, 1, -50, 2}, gold);
    Session* s = server.players.FindByName("Steve");
    CHECK(s && s->InGame());
    if (s)
        s->Teleport(10.5, -40.0 + 1.62, 20.5);
    CHECK(server.SetEmbeddedPaused(true));
    steve.Settle(1);
    WorldStorage& storage = *server.saver.Storage();
    CHECK(storage.Flush());
    ChunkColumn chunk;
    CHECK(storage.LoadChunk(kOverworld, {0, 0}, chunk) && chunk.Get(1, -50, 2) == gold);
    perlin::nbt::Value player;
    CHECK(storage.LoadPlayer("name_steve", player));
    const auto* at = player.Find("Pos");
    CHECK(at && at->list.size() == 3 && std::abs(at->list[2].real - 20.5) < 0.01);
    steve.Leave();
    server.Stop();
}

static void DamagedLevelFile(const fs::path& dir) {
    WorldStorage storage;
    std::string error;
    CHECK(storage.Open((dir / "damaged").string(), error));
    LevelInfo info;
    info.seed = 77;
    CHECK(storage.SaveLevel(info) && storage.SaveLevel(info));
    fs::resize_file(dir / "damaged" / "level.dat", 0);
    LevelInfo back;
    CHECK(storage.LoadLevel(back) && back.seed == 77);
}

int main() {
    RoundTripSections();

    const fs::path dir = fs::temp_directory_path() / "perlite_storage_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    NetherBiomes(dir);
    QueuedSaves(dir);
    OwnerOfAGameWorld();

    uint16_t gold = 0;
    {
        Server server(Config(dir));
        std::string error;
        CHECK(server.Start(error));
        CHECK(server.saver.Storage());
        gold = BlockCatalog::Instance().DefaultBlock("minecraft:gold_block");
        CHECK(gold != BlockRegistry::kAir);
        server.dimensions.World(kOverworld).Load({0, 0});
        server.dimensions.World(kOverworld).Load({-3, 5});
        server.blocks.Write({kOverworld, 1, -50, 2}, gold);
        server.blocks.Write({kOverworld, -40, -45, 85}, gold);
        server.clock.SetDayTime(17000, server.players);
        Client steve(server, "Steve");
        steve.Join();
        Session* s = server.players.FindByName("Steve");
        CHECK(s && s->InGame());
        if (s) {
            s->Teleport(10.5, -40.0 + 1.62, 20.5);
            const CatalogItem* diamond = BlockCatalog::Instance().ItemByName("minecraft:diamond");
            CHECK(diamond != nullptr);
            if (diamond)
                s->Inventory().Give(diamond->networkId, 5);
            const uint16_t chest = BlockCatalog::Instance().DefaultBlock("minecraft:chest");
            server.blocks.Write({kOverworld, 11, -40, 21}, chest);
            CHECK(server.blockUse.Use(*s, {kOverworld, 11, -40, 21}));
            if (diamond && s->Inventory().container.size() == 27) {
                s->Inventory().container[4] = s->Inventory().MakeStack(diamond->networkId, 7);
                server.windows.Sync(*s);
            }
            server.windows.Close(*s);
            const auto* wart = BlockCatalog::Instance().ItemByName("minecraft:nether_wart");
            const auto* potion = BlockCatalog::Instance().ItemByName("minecraft:potion");
            const auto* blaze = BlockCatalog::Instance().ItemByName("minecraft:blaze_powder");
            CHECK(wart && potion && blaze);
            server.blocks.Write({kOverworld, 12, -40, 21},
                                BlockCatalog::Instance().DefaultBlock("minecraft:brewing_stand"));
            CHECK(server.blockUse.Use(*s, {kOverworld, 12, -40, 21}));
            if (wart && potion && blaze && s->Inventory().container.size() == 5) {
                auto& slots = s->Inventory().container;
                slots[0] = s->Inventory().MakeStack(wart->networkId, 2);
                slots[1] = s->Inventory().MakeStack(potion->networkId, 1);
                slots[4] = s->Inventory().MakeStack(blaze->networkId, 2);
                server.windows.Sync(*s);
            }
            server.windows.Close(*s);
        }
        steve.Leave();
        server.Stop();
    }
    CHECK(fs::exists(dir / "worlds" / "Storage Test" / "level.dat"));
    CHECK(fs::exists(dir / "worlds" / "Storage Test" / "db"));
    {
        ServerConfig again = Config(dir);
        again.seed = 1;
        Server server(again);
        std::string error;
        CHECK(server.Start(error));
        CHECK(server.config.seed == 424242);
        CHECK(server.clock.dayTime >= 17000 && server.clock.dayTime < 17300);
        server.dimensions.World(kOverworld).Load({0, 0});
        server.dimensions.World(kOverworld).Load({-3, 5});
        CHECK(server.dimensions.World(kOverworld).GetBlock(1, -50, 2) == gold);
        CHECK(server.dimensions.World(kOverworld).GetBlock(-40, -45, 85) == gold);
        // Another program left a sign beside the chest and the brewing stand.
        WorldStorage& storage = *server.saver.Storage();
        auto actors = storage.LoadBlockEntities(kOverworld, {0, 1});
        const size_t containers = actors.size();
        CHECK(containers == 2);
        actors.push_back(perlin::nbt::Value::Make(perlin::nbt::Compound));
        actors.back().SetString("id", "Sign");
        storage.SaveBlockEntities(kOverworld, {0, 1}, actors);
        Client steve(server, "Steve");
        steve.Join();
        Session* s = server.players.FindByName("Steve");
        CHECK(s && s->InGame());
        if (s) {
            CHECK(std::abs(s->X() - 10.5) < 0.01 && std::abs(s->Z() - 20.5) < 0.01);
            const CatalogItem* diamond = BlockCatalog::Instance().ItemByName("minecraft:diamond");
            int diamonds = 0;
            for (const ItemStack& stack : s->Inventory().main)
                if (diamond && stack.networkId == diamond->networkId)
                    diamonds += stack.count;
            CHECK(diamonds == 5);
            server.Tick();
            CHECK(server.blockUse.Use(*s, {kOverworld, 11, -40, 21}));
            CHECK(s->Inventory().container.size() == 27 && diamond &&
                  s->Inventory().container[4].networkId == diamond->networkId &&
                  s->Inventory().container[4].count == 7);
            server.windows.Close(*s);
            CHECK(server.blockUse.Use(*s, {kOverworld, 12, -40, 21}));
            const auto& brew = s->Inventory().container;
            const auto* wart = BlockCatalog::Instance().ItemByName("minecraft:nether_wart");
            const auto* potion = BlockCatalog::Instance().ItemByName("minecraft:potion");
            CHECK(brew.size() == 5 && wart && potion && brew[0].networkId == wart->networkId &&
                  brew[0].count == 2 && brew[1].networkId == potion->networkId && brew[1].count == 1);
            server.windows.Close(*s);
        }
        CHECK(steve.start && std::abs(steve.start->playerPosition.x - 10.5f) < 0.01f);
        for (int save = 0; save < 3; save++) {
            server.saver.Save();
            const auto saved = storage.LoadBlockEntities(kOverworld, {0, 1});
            CHECK(saved.size() == containers + 1 && std::ranges::count_if(saved, [](const auto& e) {
                                                        return e.String("id") == "Sign";
                                                    }) == 1);
        }
        steve.Leave();
        server.Stop();
    }
    {
        // A world keeps what it was made with: reopened by a host that asks for the default generator and other
        // settings, it is still flat, and its in-process game mode, difficulty and cheats are the saved ones.
        ServerConfig again = Config(dir);
        again.generator = "vanilla";
        again.gameMode = 1;
        again.difficulty = 3;
        again.allowCheats = true;
        again.generateStructures = true;
        Server server(again);
        std::string error;
        CHECK(server.Start(error));
        CHECK(server.config.generator == "flat");
        CHECK(server.config.gameMode == 0);
        CHECK(server.config.difficulty == 1);
        CHECK(!server.config.allowCheats);
        server.Stop();
    }
    for (const auto& profile : perlin::worldgen::kGenerators) {
        ServerConfig made = Config(dir);
        made.generator = profile.id;
        made.superflat = true;
        made.worldFolder = "Flat-" + made.generator;
        std::string error;
        {
            Server server(made);
            CHECK(server.Start(error));
            server.Stop();
        }
        made.generator = "bedrock";
        made.superflat = false;
        Server reopened(made);
        CHECK(reopened.Start(error));
        CHECK(reopened.config.Flat());
        CHECK(reopened.config.generator == profile.id);
        CHECK(reopened.config.Rules().buildCeiling == profile.rules.buildCeiling);
        reopened.Stop();
    }
    {
        // A world folder apart from its name, with the settings of a creation screen and a bonus chest.
        ServerConfig made = Config(dir);
        made.levelName = "My: World";
        made.worldFolder = "My_ World (1)";
        made.difficulty = 3;
        made.allowCheats = true;
        made.generateStructures = false;
        made.bonusChest = true;
        made.seed = 777;
        Server server(made);
        std::string error;
        CHECK(server.Start(error));
        const int sx = static_cast<int>(std::floor(server.spawn.x)),
                  sz = static_cast<int>(std::floor(server.spawn.z));
        server.dimensions.World(kOverworld).Load({sx >> 4, sz >> 4});
        server.Tick();
        const uint16_t chest = BlockCatalog::Instance().DefaultBlock("minecraft:chest");
        int chests = 0;
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = -64; y < 320; y++)
                    if (server.dimensions.World(kOverworld).GetBlock((sx & ~15) + x, y, (sz & ~15) + z) ==
                        chest)
                        chests++;
        CHECK(chests == 1);
        server.Stop();
        CHECK(fs::exists(dir / "worlds" / "My_ World (1)" / "level.dat"));
        ServerConfig plain = Config(dir);
        plain.worldFolder = "My_ World (1)";
        Server reopened(plain);
        CHECK(reopened.Start(error));
        CHECK(reopened.config.levelName == "My: World");
        CHECK(reopened.config.difficulty == 3 && reopened.config.allowCheats);
        CHECK(!reopened.config.generateStructures && !reopened.config.bonusChest);
        reopened.Stop();
    }
    {
        // A world of the game that nobody has spawned in yet has no height for its spawn.
        ServerConfig made = Config(dir);
        made.worldFolder = "Imported";
        std::string error;
        Server first(made);
        CHECK(first.Start(error));
        first.Stop();
        const fs::path levelDat = dir / "worlds" / "Imported" / "level.dat";
        perlin::nbt::Value level;
        uint32_t version = 0;
        CHECK(perlin::ReadLevelDat(levelDat, level, version));
        level.SetInt("SpawnY", 32767);
        CHECK(perlin::WriteLevelDat(levelDat, level, version));
        Server reopened(made);
        CHECK(reopened.Start(error));
        CHECK(reopened.spawn.y <= RangeOf(kOverworld).MaxY());
        reopened.dimensions.World(kOverworld).Load(reopened.spawn.Chunk());
        reopened.Tick();
        CHECK(!reopened.spawn.unsettled);
        CHECK(reopened.dimensions.World(kOverworld)
                  .GetBlock(reopened.spawn.x, reopened.spawn.y - 1, reopened.spawn.z) != BlockRegistry::kAir);
        reopened.Stop();
    }
    PauseSaves(dir);
    DamagedLevelFile(dir);
    fs::remove_all(dir, ec);
    if (g_failed) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failed);
        return 1;
    }
    std::puts("server_storage_test ok");
    return 0;
}
