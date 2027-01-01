#include "server/level/WorldSaver.hpp"

#include "util/Log.hpp"
#include "network/session/Session.hpp"
#include "server/Config.hpp"
#include "server/level/ActorWorlds.hpp"
#include "server/level/Dimensions.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/Portals.hpp"
#include "server/level/Weather.hpp"
#include "server/level/WorldClock.hpp"
#include "server/level/WorldSpawn.hpp"
#include "server/player/PlayerList.hpp"
#include "world/container/Containers.hpp"
#include "world/level/end/DragonFight.hpp"
#include "world/actor/component/Shooter.hpp"
#include "world/actor/component/Tamed.hpp"
#include "world/actor/storage/ActorStorage.hpp"
#include "world/level/storage/WorldStorage.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <string_view>
#include <vector>

namespace perlin::server {
    namespace fs = std::filesystem;

    namespace {
        std::string FolderOf(const ServerConfig& config) {
            std::string name = !config.worldFolder.empty() ? config.worldFolder
                               : config.levelName.empty()  ? std::string("Bedrock level")
                                                           : config.levelName;
            for (char& c : name)
                if (std::string_view("/\\:*?\"<>|").contains(c))
                    c = '_';
            return name == "." || name == ".." ? "world" : name;
        }
        // A dimension of a content mod that is gone keeps its actors on disk.
        bool Kept(const Dimensions& dimensions, int dimension) {
            return dimension != kCustom || dimensions.Loaded(dimension);
        }
    }

    WorldSaver::WorldSaver(const SavedParts& parts) : parts(parts) {}
    WorldSaver::~WorldSaver() = default;

    bool WorldSaver::Open(std::string& error) {
        const ServerConfig& config = parts.config;
        if (config.worldStorage != "leveldb" || config.dataDir.empty())
            return true;
        if (!LevelDb::Available()) {
            LogWarn("perlite",
                    "This build cannot save worlds (no LevelDB); the world is kept in memory only");
            return true;
        }
        const std::string dir = (fs::path(config.dataDir) / "worlds" / FolderOf(config)).string();
        auto world = std::make_unique<WorldStorage>();
        std::string why;
        if (!world->Open(dir, why)) {
            error = "cannot open the world at " + dir + ": " + why;
            return false;
        }
        LevelInfo info;
        info.name = config.levelName;
        known = world->LoadLevel(info);
        if (known && !info.perliteGenerator.empty() && !worldgen::FindGenerator(info.perliteGenerator)) {
            error = "Unsupported saved generator: " + info.perliteGenerator;
            return false;
        }
        if (known)
            Restore(info);
        const auto seed = static_cast<int64_t>(config.seed);
        if (known)
            Log("perlite", "Loaded world '{}' from {} (seed {})", info.name, dir, seed);
        else
            Log("perlite", "Creating a new world in {} (seed {})", dir, seed);
        storage = std::move(world);
        parts.dimensions.SetStore(storage.get());
        parts.portals.Load(storage->Directory());
        parts.fight.Load(storage->Directory());
        lastSave = std::chrono::steady_clock::now();
        return true;
    }

    void WorldSaver::Restore(const LevelInfo& info) {
        ServerConfig& config = parts.config;
        config.seed = info.seed;
        config.randomSeed = false;
        // What the world was made with stays with it: a flat world reopened keeps generating flat chunks.
        config.superflat = info.generator == 2;
        if (config.superflat && info.perliteGenerator.empty())
            config.generator = "flat";
        else {
            if (info.perliteGenerator == "vanilla")
                LogWarn(
                    "perlite",
                    "World contains legacy Java-derived chunks; new chunks use Bedrock terrain. Back up the world before exploring new areas.");
            config.generator = info.perliteGenerator.empty() || info.perliteGenerator == "vanilla"
                                   ? "bedrock"
                                   : info.perliteGenerator;
        }
        config.generateStructures = info.generateStructures;
        // Hardcore is chosen when a world is made and stays with it, on dedicated servers too.
        config.hardcore = info.hardcore;
        if (!info.flatLayers.empty())
            config.SetProperty("perlite-flat-layers", info.flatLayers);
        config.bonusChest = false;
        // A world played in-process (singleplayer) also keeps its name, game mode, difficulty and cheats
        // setting; a dedicated server's server.properties decides those, as Bedrock Dedicated Server's does.
        if (config.loopbackOnly) {
            if (!info.name.empty())
                config.levelName = info.name;
            if (info.gameType == 0 || info.gameType == 1 || info.gameType == 2)
                config.gameMode = info.gameType;
            config.difficulty = std::clamp(info.difficulty, 0, 3);
            config.allowCheats = info.commandsEnabled;
        }
        if (config.hardcore)
            config.difficulty = 3;
        parts.spawn.x = info.spawnX;
        parts.spawn.y = info.spawnY;
        parts.spawn.z = info.spawnZ;
        parts.clock.dayTime = info.time;
        parts.clock.tick = static_cast<uint64_t>(std::max<int64_t>(0, info.currentTick));
        parts.weather.Restore(info.raining, info.thundering);
        for (const auto& [rule, value] : info.boolRules)
            parts.rules.Restore(rule, true, value ? 1 : 0);
        for (const auto& [rule, value] : info.intRules)
            parts.rules.Restore(rule, false, value);
    }

    LevelInfo WorldSaver::Describe() const {
        const ServerConfig& config = parts.config;
        LevelInfo info;
        info.name = config.levelName;
        info.seed = config.seed;
        info.spawnX = parts.spawn.x;
        info.spawnY = parts.spawn.y;
        info.spawnZ = parts.spawn.z;
        info.time = parts.clock.dayTime;
        info.currentTick = static_cast<int64_t>(parts.clock.tick);
        info.gameType = config.gameMode;
        info.difficulty = config.difficulty;
        info.generator = config.Flat() ? 2 : 1;
        info.perliteGenerator = config.generator;
        info.commandsEnabled = config.allowCheats;
        info.hardcore = config.hardcore;
        if (config.Flat()) {
            for (const FlatLayer& l : config.flatLayers)
                info.flatLayers +=
                    (info.flatLayers.empty() ? "" : ",") + l.block + "*" + std::to_string(l.count);
        }
        info.generateStructures = config.generateStructures;
        info.raining = parts.weather.Raining();
        info.thundering = parts.weather.Thundering();
        for (const auto& [name, rule] : parts.rules.All()) {
            if (rule.boolean)
                info.boolRules.emplace_back(name, rule.value != 0);
            else
                info.intRules.emplace_back(name, rule.value);
        }
        return info;
    }

    bool WorldSaver::LoadActors(std::string& error) {
        for (int d = 0; storage && d < kDimensionCount; ++d) {
            nbt::Value data;
            if (!Kept(parts.dimensions, d) ||
                (storage->LoadActors(d, data) && actor::loadActors(parts.actors.In(d).World(), data)))
                continue;
            error = "invalid or unsupported saved Perlite actors in dimension " + std::to_string(d) +
                    "; restore a backup or enable its required mods";
            return false;
        }
        return true;
    }

    void WorldSaver::SaveLevel() {
        if (storage)
            storage->SaveLevel(Describe());
    }

    void WorldSaver::Save(bool announce) {
        if (!storage)
            return;
        const auto began = std::chrono::steady_clock::now();
        if (announce) {
            Log("perlite", "Saving players");
            Log("perlite", "Saving chunks for level '{}'/minecraft:overworld", parts.config.levelName);
        }
        for (const Session* s : parts.players.InGame())
            SavePlayer(*s);
        const size_t chunksSaved = parts.dimensions.SaveDirty();
        parts.containers.Save(*storage);
        for (int d = 0; d < kDimensionCount; ++d)
            if (Kept(parts.dimensions, d))
                storage->SaveActors(d, actor::saveActors(parts.actors.In(d).World()));
        parts.portals.Save(storage->Directory());
        parts.fight.Save();
        SaveLevel();
        std::string error;
        if (!announce)
            storage->FlushSoon();
        else if (!storage->Flush(&error))
            LogError("perlite", "Saving the world failed: {}", error);
        lastSave = std::chrono::steady_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(lastSave - began).count();
        if (announce)
            Log("perlite", "All chunks are saved ({} chunks, {} ms)", chunksSaved, ms);
    }

    void WorldSaver::EmergencySave() {
        static std::atomic<bool> once{false};
        if (!storage || once.exchange(true))
            return;
        try {
            LogWarn("perlite", "Saving the world before exiting");
            Save(true);
            Log("perlite", "World saved");
        } catch (...) {}
    }

    void WorldSaver::Autosave() {
        const auto every = std::chrono::seconds(parts.config.autosaveSeconds);
        if (!held && every.count() > 0 && std::chrono::steady_clock::now() - lastSave >= every)
            Save();
    }

    void WorldSaver::LoadPlayer(Session& who) {
        if (!storage)
            return;
        nbt::Value data;
        const std::string id = who.StorageId();
        if (!storage->LoadPlayer(id, data)) {
            const std::string earlier = who.OwnsWorld() ? EarlierIdOf(who) : std::string();
            if (!earlier.empty() && storage->LoadPlayer(earlier, data))
                PassOn(earlier, id);
            else if (!who.OwnsWorld() || !storage->LoadGameOwner(data))
                return;
        }
        who.LoadState(data);
    }

    // Worlds used to keep their owner under the id or the name of the account.
    std::string WorldSaver::EarlierIdOf(const Session& owner) const {
        std::vector<std::string> named = storage->PlayerIds();
        if (!owner.Xuid().empty() && std::ranges::contains(named, owner.Xuid()))
            return owner.Xuid();
        std::erase_if(named, [](const std::string& id) {
            return !id.starts_with("name_");
        });
        if (std::ranges::find(named, owner.NameId()) != named.end())
            return owner.NameId();
        return named.size() == 1 ? named.front() : std::string();
    }

    void WorldSaver::PassOn(const std::string& from, const std::string& to) {
        for (int d = 0; d < kDimensionCount; ++d) {
            auto& actors = parts.actors.In(d).World();
            for (const auto [mob, tamed] : actors.view<actor::Tamed>().each())
                if (tamed.account == from)
                    tamed.account = to;
            for (const auto [shot, shooter] : actors.view<actor::Shooter>().each())
                if (shooter.account == from)
                    shooter.account = to;
        }
    }

    void WorldSaver::SavePlayer(const Session& who) const {
        if (storage && !who.Name().empty())
            storage->SavePlayer(who.StorageId(), who.SaveState());
    }

    void WorldSaver::Close() {
        if (!storage)
            return;
        Log("perlite", "Saving worlds");
        Save(true);
        parts.dimensions.SetStore(nullptr);
        storage->Close();
        storage.reset();
    }
}
