#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/java/JavaPlayState.hpp"
#include <cmath>

namespace perlin {
    namespace {
        auto LegacyStates() {
            std::unordered_map<std::string, uint16_t> result;
            for (uint16_t i = 0; i < 198 * 16; i++)
                result.try_emplace(java::LegacyBlock(i), i);
            result["minecraft:cave_air"] = 0;
            result["minecraft:void_air"] = 0;
            result["minecraft:grass"] = 31 * 16 + 1;
            return result;
        }
    }

    std::pair<uint16_t, uint16_t> GameSession::Java1201Block(uint32_t state) {
        if (auto found = javaPlay.modernBlocks.find(state); found != javaPlay.modernBlocks.end())
            return found->second;

        static const auto legacy = LegacyStates();
        std::string name(java::v763::BlockName(state));
        auto it = legacy.find(name);
        const uint16_t base = it == legacy.end() ? 16 : it->second;
        const auto raw = java::v763::CollisionState(state, base);
        uint16_t local = 0;

        if (raw && (it != legacy.end() || name == "minecraft:snow")) {
            local = JavaBlock(raw);
        } else if (raw) {
            const auto hash = blockPalette.FindHashMatching(name, java::LegacyProperties(raw));
            local = hash ? blockPalette.Intern(hash) : JavaBlock(raw);
        }

        return javaPlay.modernBlocks.emplace(state, std::pair{local, raw}).first->second;
    }

    java::v763::Dimension GameSession::JavaDimension() const {
        std::lock_guard lock(worldState.settingsMutex);
        return javaPlay.dimension;
    }

    float GameSession::JavaMiningProgress(uint16_t state,
                                          const physics::java189::MiningConditions& input) const {
        std::lock_guard lock(worldExtraMutex);
        return java::v763::MiningProgress(state, javaPlay.state1201.tags, input);
    }

    void GameSession::SetJavaBiomeName(uint8_t id, const std::string& name) {
        javaPlay.localBiomes.try_emplace(name, id);
    }

    bool GameSession::Java1201World(java::Reader& in, bool respawn) {
        uint32_t eid = 0;
        uint8_t mode = 0;
        if (!respawn) {
            eid = in.U32();
            bool hard = in.U8() != 0;
            mode = in.U8() | (hard ? 8 : 0);
            in.U8();
            auto levels = in.Var();
            if (levels > 4096)
                return false;
            for (uint32_t i = 0; i < levels; i++)
                in.String();

            javaPlay.dimensions.clear();
            javaPlay.chatTypes.clear();
            java::v763::Biomes biomes;
            java::v763::TrimRegistry trims;
            if (!java::v763::Registry(in, javaPlay.dimensions, biomes, javaPlay.chatTypes, &trims))
                return false;

            {
                std::lock_guard lock(statusMutex);
                javaPlay.trims = std::move(trims);
            }

            javaPlay.biomeIds.clear();
            for (const auto& [id, name] : biomes) {
                if (javaPlay.biomeIds.size() <= id)
                    javaPlay.biomeIds.resize(size_t(id) + 1, Chunk::DEFAULT_BIOME);

                auto local = javaPlay.localBiomes.find(name);
                if (local != javaPlay.localBiomes.end())
                    javaPlay.biomeIds[id] = local->second;
            }
        }
        auto type = in.String();
        auto key = in.String();
        auto entry = javaPlay.dimensions.find(type);
        if (entry == javaPlay.dimensions.end())
            return false;
        auto dim = entry->second;
        if (dim.bottom < -4 || dim.sections < 1 || dim.bottom + dim.sections > 20)
            return false;
        in.U64();
        if (respawn) {
            mode = in.U8();
            in.U8();
        } else {
            in.Var();
            loadProgress.grantedRadius = std::min(in.Var(), 32u);
            javaPlay.state1201.simulationDistance = in.Var();
            in.U8();
            in.U8();
        }
        in.U8();
        bool flat = in.U8() != 0;
        if (respawn)
            in.U8();
        if (in.U8()) {
            in.String();
            in.U64();
        }
        in.Var();
        if (!in.ok || in.Remaining())
            return false;

        const int wire = type == "minecraft:the_nether" ? -1 : type == "minecraft:the_end" ? 1 : 0;
        if (respawn) {
            int difficulty;
            {
                std::lock_guard lock(worldState.settingsMutex);
                difficulty = worldState.settings.difficulty;
            }

            const bool changed = javaPlay.worldKey != key || javaPlay.wireDimension != wire;
            if (!RespawnJavaWorld(mode, wire, difficulty, flat, changed))
                return false;
        } else if (!JoinJavaWorld(eid, mode, wire, 0, flat)) {
            return false;
        }

        javaPlay.predictions = {};
        javaPlay.collisionPose = {};
        javaPlay.worldKey = std::move(key);
        {
            std::lock_guard lock(worldState.settingsMutex);
            javaPlay.dimension = dim;
        }

        javaPlay.skyLight = dim.sky;
        return true;
    }

    void GameSession::ApplyJavaBiomes(int x, int z, int y, const std::array<uint16_t, 64>& samples) {
        std::array<uint8_t, 4096> biomes;
        for (size_t j = 0; j < biomes.size(); ++j) {
            const auto bx = (j >> 8) / 4;
            const auto bz = ((j >> 4) & 15) / 4;
            const auto by = (j & 15) / 4;
            const auto id = samples[by * 16 + bz * 4 + bx];
            biomes[j] = id < javaPlay.biomeIds.size() ? javaPlay.biomeIds[id] : Chunk::DEFAULT_BIOME;
        }

        netLevel.SetBiomeSubChunk(x, z, y, biomes.data());
    }

    bool GameSession::DecodeJavaWorldEvent(uint32_t id, java::Reader& in) {
        namespace modern = java::v763;

        switch (id) {
        case 0x09: {
            const auto packed = in.U64();
            const auto action = in.U8();
            const auto value = in.U8();
            const auto block = modern::BlockType(in.Var());
            if (!in.ok || block.empty())
                return false;

            const int x = modern::Signed(packed >> 38, 26);
            const int y = modern::Signed(packed, 12);
            const int z = modern::Signed(packed >> 12, 26);
            if (block == "minecraft:piston" || block == "minecraft:sticky_piston") {
                const auto dimension = JavaDimension();
                physics::java1201::PistonWorld world;
                world.bottom = dimension.bottom * 16;
                world.top = world.bottom + dimension.sections * 16;
                world.border = JavaBorder();
                world.state = [&](physics::java1201::PistonCell position) -> uint16_t {
                    const auto [bx, by, bz] = position;
                    const auto states = netLevel.JavaStatesSnapshot(bx >> 4, bz >> 4);
                    return states ? states->WireState(bx, by, bz) : UINT16_MAX;
                };

                world.motion = [&](physics::java1201::PistonCell position)
                    -> std::optional<physics::java1201::MovingBlock> {
                    const auto [bx, by, bz] = position;
                    const auto states = netLevel.JavaStatesSnapshot(bx >> 4, bz >> 4);
                    const auto* piston = states ? states->PistonAt(bx, by, bz) : nullptr;
                    if (piston)
                        return piston->block;

                    return std::nullopt;
                };

                const bool sticky = block == "minecraft:sticky_piston";
                const auto changes =
                    physics::java1201::PlanPiston(world, {x, y, z}, sticky, action, value & 7);
                for (const auto& change : changes) {
                    const auto [bx, by, bz] = change.position;
                    if (change.motion) {
                        const auto [local, raw] = Java1201Block(change.motion->state);
                        const JavaPiston piston{*change.motion, local, raw};
                        netLevel.SetJavaBlock(bx, by, bz, local, raw, change.wire, &piston);
                    } else {
                        const auto [local, raw] = Java1201Block(change.wire);
                        netLevel.SetJavaBlock(bx, by, bz, local, raw, change.wire);
                    }
                }

                return true;
            }

            if (block == "minecraft:note_block") {
                java::Writer event;
                event.Position(x, y, z);
                event.U8(action);
                event.U8(value);
                event.Var(25);
                java::Reader body{event.bytes};
                return DecodeJavaPacket(0x24, body);
            }

            if (action == 1 && (block == "minecraft:chest" || block == "minecraft:trapped_chest" ||
                                block == "minecraft:ender_chest" || block.ends_with("shulker_box")))
                blockEntities.SetLidOpen(x, y, z, value != 0);

            return true;
        }

        case 0x0d:
            return Java1201Biomes(in);

        case 0x18: {
            const auto victim = in.Var();
            in.Var();
            const auto cause = in.Var();
            const auto direct = in.Var();
            std::optional<glm::dvec3> origin;
            if (in.U8())
                origin = glm::dvec3{in.F64(), in.F64(), in.F64()};

            if (!in.ok)
                return false;

            if (victim == motionState.runtimeId) {
                entity::Entity attacker;
                const auto source = direct ? direct : cause;
                if (!origin && source && entities.Find(source - 1, attacker))
                    origin = attacker.pos;

                // The separate hurt animation packet triggers the camera shake.
                if (origin && std::isfinite(origin->x) && std::isfinite(origin->z))
                    NoteKnockback(javaPlay.position[0] - origin->x, javaPlay.position[2] - origin->z);
            } else {
                entities.Hurt(victim);
            }

            return true;
        }

        case 0x26: {
            java::ParticleBurst burst;
            uint32_t state = 0;
            if (!modern::ReadParticle(in, burst, state))
                return false;

            if (burst.Finite() && burst.SpawnCount()) {
                ParticleEvent event;
                if (burst.IsBlock())
                    event.data = Java1201Block(state).first;

                event.javaBurst = burst;
                PushParticle(std::move(event));
            }

            return true;
        }

        case 0x2e: {
            const auto body = in.data.subspan(in.at);
            const glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const float yaw = in.F32();
            const float pitch = in.F32();
            if (!in.ok || in.Remaining() ||
                !java::ValidPositionLook({{position.x, position.y, position.z}, yaw, pitch}))
                return false;

            const auto vehicle = motionState.ridingUid.load();
            if (!vehicle || !motionState.ridingDriver.load())
                return true;

            entities.CorrectJavaVehicle(vehicle, position, yaw, pitch);
            return JavaTransport()->Send(0x18, body);
        }

        case 0x3b: {
            const auto anchor = in.Var();
            glm::dvec3 target{in.F64(), in.F64(), in.F64()};
            if (in.U8()) {
                const auto eid = in.Var();
                const auto eyes = in.Var();
                if (eyes > 1)
                    return false;

                entity::Entity entity;
                if (entities.Find(eid, entity)) {
                    target = entity.pos;
                    if (eyes)
                        target.y += entity.isPlayer ? 1.62 : std::max(0.f, entity.boxHeight) * 0.85;
                }
            }

            if (!in.ok || anchor > 1 || !java::ValidPositionLook({{target.x, target.y, target.z}}))
                return false;

            const double dx = target.x - javaPlay.position[0];
            const double dy = target.y - javaPlay.position[1] - (anchor ? javaPlay.eyeHeight : 0.f);
            const double dz = target.z - javaPlay.position[2];

            ServerMotion motion;
            motion.hasRotation = true;
            motion.yaw = glm::degrees(std::atan2(-dx, dz));
            motion.pitch = -glm::degrees(std::atan2(dy, std::hypot(dx, dz)));
            QueueServerMotion(motion);
            return true;
        }

        case 0x4e:
            javaPlay.state1201.centerX = int32_t(in.Var());
            javaPlay.state1201.centerZ = int32_t(in.Var());
            return in.ok;

        case 0x53: {
            const auto eid = in.U32();
            const auto holder = in.U32();
            entity::Entity mob;
            if (in.ok && entities.Find(eid, mob)) {
                const auto leash = entity::flag::Leashed;
                entities.SetFlags(eid, holder ? mob.flags | leash : mob.flags & ~leash);
            }

            return in.ok;
        }

        case 0x5c:
            javaPlay.state1201.simulationDistance = in.Var();
            return in.ok;

        case 0x63: {
            const auto flags = in.U8();
            SoundRequest sound;
            sound.kind = SoundRequest::Kind::Stop;
            if (flags & 1)
                sound.javaSource = in.Var();

            if (flags & 2) {
                sound.name = in.String();
                if (sound.name.starts_with("minecraft:"))
                    sound.name.erase(0, 10);
            }

            if (!in.ok || flags > 3 || ((flags & 2) && sound.name.empty()))
                return false;

            sound.stopAll = flags == 0;
            PushSound(std::move(sound));
            return true;
        }

        case 0x66: {
            // No debug query is outstanding. Unsolicited replies cannot update the world.
            in.Var();
            json::Value response;
            return java::ReadJavaNbt(in, response);
        }

        default:
            return false;
        }
    }

    bool GameSession::Java1201Biomes(java::Reader& in) {
        const auto count = in.Var();
        if (!javaPlay.joined || count > in.Remaining() / 9)
            return false;

        std::vector<std::array<uint16_t, 64>> sections;
        for (uint32_t column = 0; column < count; ++column) {
            const auto packed = in.U64();
            const auto x = int32_t(packed);
            const auto z = int32_t(packed >> 32);
            if (!java_session_detail::SaneColumn(x, z) ||
                !java::v763::BiomeSections(in, javaPlay.dimension.sections, sections))
                return false;

            for (int i = 0; i < javaPlay.dimension.sections; ++i)
                ApplyJavaBiomes(x, z, javaPlay.dimension.bottom + i, sections[i]);
        }

        return in.ok;
    }

    bool GameSession::Java1201Column(java::Reader& in, bool full) {
        int x = int32_t(full ? in.U32() : in.Var());
        int z = int32_t(full ? in.U32() : in.Var());
        if (!javaPlay.joined || !java_session_detail::SaneColumn(x, z))
            return false;

        std::vector<java::v763::Section> sections;
        std::vector<java::v763::BlockEntityUpdate> updates;
        if (full && !java::v763::Sections(in, javaPlay.dimension.sections, sections, updates))
            return false;
        java::v763::Light update;
        if (!update.Read(in, javaPlay.dimension.sections))
            return false;

        if (full) {
            javaPlay.predictions.Forget(x, z);
            netLevel.EnsureChunk(x, z, true);
            JavaChunkStates states;
            states.bottom = Chunk::MIN_Y / 16;

            for (int i = 0; i < javaPlay.dimension.sections; i++) {
                int y = javaPlay.dimension.bottom + i;
                auto& cells = sections[i].cells;
                std::array<uint16_t, 4096> mapped{};
                auto raw = std::make_shared<JavaChunkStates::Section>();
                for (int j = 0; j < 4096; j++) {
                    auto [local, legacy] = Java1201Block(cells[j]);
                    (*raw)[j] = legacy;
                    mapped[java::PerlinCell(j & 15, j >> 8, (j >> 4) & 15)] = local;
                }

                states.sections[y - states.bottom] = std::move(raw);
                states.wireSections[y - states.bottom] = std::make_shared<JavaChunkStates::Section>(cells);
                ApplyJavaBiomes(x, z, y, sections[i].biomes);
                netLevel.SetSubChunk(x, z, y, mapped.data());
            }
            netLevel.SetJavaStates(x, z, std::move(states), 0, true);
            blockEntities.RemoveChunk(x, z);
            for (const auto& update : updates)
                blockEntities.Set(x * 16 + update.x, update.y, z * 16 + update.z, update.data);

            netLevel.MarkComplete(x, z);
            ++loadProgress.chunksReceived;
        }
        auto light = full ? JavaChunkLight{} : netLevel.JavaLightSnapshot(x, z);
        light.bottom = Chunk::MIN_Y / 16;
        light.authoritative = true;
        light.sky = javaPlay.dimension.sky;

        // The light masks include one extra section below and above the dimension.
        const auto skyChanges = update.mask[0] | update.mask[2];
        const auto blockChanges = update.mask[1] | update.mask[3];

        for (int section = 0; section < javaPlay.dimension.sections; ++section) {
            const int maskIndex = section + 1;
            const auto bit = 1ull << maskIndex;
            if (((skyChanges | blockChanges) & bit) == 0)
                continue;

            const int sectionY = javaPlay.dimension.bottom + section;
            auto& current = light.sections[sectionY - light.bottom];
            auto cells = std::make_shared<std::array<uint8_t, 4096>>();
            if (current)
                *cells = *current;

            const auto sky = update.data[0][maskIndex];
            const auto block = update.data[1][maskIndex];

            for (size_t j = 0; j < cells->size(); ++j) {
                auto& cell = (*cells)[j];

                if (skyChanges & bit) {
                    const auto value = sky.empty() ? 0 : java::Nibble(sky, j);
                    cell = (cell & 0x0f) | (value << 4);
                }

                if (blockChanges & bit) {
                    const auto value = block.empty() ? 0 : java::Nibble(block, j);
                    cell = (cell & 0xf0) | value;
                }
            }

            current = std::move(cells);
        }

        netLevel.SetJavaLighting(x, z, std::move(light), true);
        return true;
    }
}
