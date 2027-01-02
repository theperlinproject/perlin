#include "client/features/worldview/PreviewScene.hpp"

#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/preview/PreviewWorld.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::worldview {
    namespace {
        double number(const char* value, double fallback) {
            return value ? std::atof(value) : fallback;
        }

        std::vector<std::string> split(std::string_view list, char separator) {
            std::vector<std::string> parts;
            while (!list.empty()) {
                const size_t end = std::min(list.find(separator), list.size());
                parts.emplace_back(list.substr(0, end));
                list.remove_prefix(std::min(end + 1, list.size()));
            }
            return parts;
        }

        StateValue stateValue(const std::string& text) {
            if (text == "true" || text == "false") {
                return text == "true";
            }
            if (!text.empty() && (std::isdigit(static_cast<unsigned char>(text[0])) || text[0] == '-')) {
                return static_cast<int32_t>(std::atoi(text.c_str()));
            }
            return text;
        }

        // name[state=value,...]
        uint16_t internBlock(BlockRegistry& palette, std::string name) {
            StateList states;
            if (const size_t open = name.find('['); open != std::string::npos) {
                for (const std::string& pair : split(name.substr(open + 1, name.size() - open - 2), ',')) {
                    if (const size_t equals = pair.find('='); equals != std::string::npos) {
                        states.emplace_back(pair.substr(0, equals), stateValue(pair.substr(equals + 1)));
                    }
                }
                name.resize(open);
                std::ranges::sort(states, {}, &decltype(states)::value_type::first);
            }
            return palette.Intern(BlockNetworkHash(name, states));
        }

        std::shared_ptr<entity::SkinData> previewSkin(ui::UiAssets& assets, const std::string& variant) {
            auto skin = std::make_shared<entity::SkinData>();
            skin->slim = variant.contains("alex");
            Texture texture;
            if (assets.Image(skin->slim ? "textures/entity/alex" : "textures/entity/steve", texture)) {
                skin->skinWidth = texture.width;
                skin->skinHeight = texture.height;
                skin->skinRgba.assign(texture.pixels.begin(), texture.pixels.end());
            }
            if (!variant.contains("cape")) {
                return skin;
            }
            skin->capeWidth = 64;
            skin->capeHeight = 32;
            skin->capeRgba.assign(64 * 32 * 4, 255);
            for (int y = 0; y < 32; y++) {
                for (int x = 0; x < 64; x++) {
                    const bool row = y >= 1 && y < 17;
                    const bool outer = row && x >= 1 && x < 11, inner = row && x >= 12 && x < 22;
                    const std::array<uint8_t, 3> color = outer   ? std::array<uint8_t, 3>{30, 200, 40}
                                                         : inner ? std::array<uint8_t, 3>{30, 60, 220}
                                                                 : std::array<uint8_t, 3>{120, 120, 120};
                    std::ranges::copy(color, &skin->capeRgba[(static_cast<size_t>(y) * 64 + x) * 4]);
                }
            }
            return skin;
        }
    }

    PreviewScene::PreviewScene(Deps d) : deps(d) {}

    void PreviewScene::fillItems(Equipment& equipment) const {
        static constexpr struct {
            const char* name;
            int count, maxDamage, aux;
        } items[9] = {{"minecraft:diamond_sword", 1, 1561, 120},
                      {"minecraft:grass_block", 64, 0, 0},
                      {"minecraft:oak_planks", 12, 0, 0},
                      {"minecraft:torch", 33, 0, 0},
                      {"minecraft:apple", 5, 0, 0},
                      {"minecraft:cooked_beef", 2, 0, 0},
                      {"minecraft:iron_pickaxe", 1, 250, 40},
                      {"minecraft:oak_log", 20, 0, 0},
                      {"minecraft:bucket", 1, 0, 0}};
        const bool enchanted = PERLIN_ENV("PERLIN_PREVIEW_ENCHANT") != nullptr;
        for (size_t i = 0; i < equipment.hotbar.size(); i++) {
            ui::HudItem& item = equipment.hotbar[i];
            item = {};
            item.name = items[i].name;
            item.count = items[i].count;
            item.maxDamage = items[i].maxDamage;
            item.aux = items[i].aux;
            item.enchanted = enchanted;
            if (enchanted) {
                item.enchants = {{9, 3}, {12, 2}, {17, 3}, {26, 1}};
            }
            item.nbtTags = 2;
        }
        ui::HudItem& held = equipment.hotbar[equipment.selected];
        if (const char* name = PERLIN_ENV("PERLIN_PREVIEW_ITEM")) {
            held.name = name;
            held.count = 1;
            held.maxDamage = held.aux = 0;
        }
        if (const char* list = PERLIN_ENV("PERLIN_PREVIEW_ITEMS")) {
            const auto names = split(list, ',');
            for (size_t i = 0; i < std::min(names.size(), equipment.hotbar.size()); i++) {
                ui::HudItem& item = equipment.hotbar[i];
                item = {};
                item.name = names[i];
                item.count = 1;
                if (const char* dye = PERLIN_ENV("PERLIN_PREVIEW_DYE")) {
                    item.hasColor = true;
                    item.color = static_cast<int32_t>(std::strtoul(dye, nullptr, 16));
                }
            }
        }
        if (PERLIN_ENV("PERLIN_PREVIEW_EMPTYHAND")) {
            held = {};
        }
    }

    void PreviewScene::update(FrameContext& f, const Stage& stage) {
        auto& [renderer, levelRenderer, loop] = stage;
        if (!loop.preview) {
            return;
        }
        f.preview.showSelf = PERLIN_ENV("PERLIN_PREVIEW_SELF") != nullptr;
        f.preview.showOutline = PERLIN_ENV("PERLIN_PREVIEW_AIM") != nullptr;
        f.preview.burning = PERLIN_ENV("PERLIN_PREVIEW_FIRE") != nullptr;
        if (!loop.previewLevel) {
            buildLevel(f, loop, levelRenderer);
        }
        if (!loop.previewLevel) {
            return;
        }
        Level& level = *loop.previewLevel;
        if (!edited && f.frameStart - readyAt > std::chrono::seconds(4)) {
            edited = true;
            editBlocks(level);
        }
        if (f.preview.showOutline) {
            aim(level, levelRenderer);
        }
        if (f.live) {
            return;
        }
        if (!deps.uiAssets.VanillaRoot().empty()) {
            if (!spawned) {
                spawned = true;
                spawnEntities();
            }
            poseEntities(f, loop.frameEntities);
        }
        crackBlock();
        breakBlock(f.dt, level);
    }

    void PreviewScene::buildLevel(const FrameContext& f, FrameLoop& loop, LevelRenderer& levelRenderer) {
        if (lastNote == TimePoint{}) {
            lastNote = f.frameStart;
        }
        if (f.frameStart - lastNote > std::chrono::seconds(3)) {
            lastNote = f.frameStart;
            Log("preview", "waiting: ready={} complete={}", levelRenderer.Blocks().Ready(),
                levelRenderer.Blocks().Complete());
        }
        if (!levelRenderer.Blocks().Ready()) {
            return;
        }
        auto built = std::make_unique<Level>();
        if (BuildPreviewWorld(*built, 7)) {
            loop.previewLevel = std::move(built);
            readyAt = f.frameStart;
            Log("preview", "world built");
        }
    }

    void PreviewScene::editBlocks(Level& level) {
        const char* edits = PERLIN_ENV("PERLIN_PREVIEW_EDIT");
        if (!edits) {
            return;
        }
        const glm::ivec3 origin(glm::floor(glm::vec3(deps.camera.x, deps.camera.y, deps.camera.z)));
        for (const std::string& edit : split(edits, ';')) {
            glm::ivec3 offset(0);
            char name[512] = {0};
            if (std::sscanf(edit.c_str(), "%d,%d,%d,%511s", &offset.x, &offset.y, &offset.z, name) == 4) {
                const glm::ivec3 at = origin + offset;
                level.SetBlock(at.x, at.y, at.z, internBlock(deps.blockRegistry, name));
            }
        }
        Log("preview", "edits applied");
    }

    void PreviewScene::spawnEntities() {
        const char* list = PERLIN_ENV("PERLIN_PREVIEW_ENTITIES");
        if (!list) {
            return;
        }
        auto names = split(list, ',');
        std::erase(names, std::string{});
        const Camera& camera = deps.camera;
        entity::EntityTracker& entities = deps.entities;
        const float yawRadians = glm::radians(camera.yaw);
        const glm::dvec3 forward(std::cos(yawRadians), 0.0, std::sin(yawRadians));
        const glm::dvec3 right(-forward.z, 0.0, forward.x);
        const double groundY = number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_Y"), camera.y - 1.62);
        const double distance = number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_DIST"), 4.0);
        const double spacing = number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_SPACING"), 1.8);
        const auto turn = static_cast<float>(number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_YAW"), 0.0));
        const auto pitch = static_cast<float>(number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_PITCH"), 0.0));
        const float yaw = camera.yaw - 90.0f + 180.0f + turn;
        for (size_t i = 0; i < names.size(); i++) {
            std::string type = names[i], variant;
            if (const size_t colon = type.find(':'); colon != std::string::npos) {
                variant = type.substr(colon + 1);
                type.resize(colon);
            }
            const glm::dvec3 at = glm::dvec3(camera.x, groundY, camera.z) + forward * distance +
                                  right * ((static_cast<double>(i) - (names.size() - 1) * 0.5) * spacing);
            const uint64_t id = 1000 + i;
            const auto uniqueId = static_cast<int64_t>(id);
            if (type == "item") {
                entities.AddItem(id, uniqueId, at,
                                 "minecraft:" + (variant.empty() ? std::string("diamond_sword") : variant),
                                 variant.contains("stack") ? 40 : 1, 0, 0, false);
            } else if (type == "player") {
                const std::string uuid = "preview" + std::to_string(i);
                entities.AddPlayer(id, uniqueId, uuid, "Steve", at, 0.0f, yaw, yaw, 0, "");
                entities.SetSkin(uuid, previewSkin(deps.uiAssets, variant));
            } else {
                std::string name = "minecraft:" + type;
                if (const size_t slash = type.find('/'); slash != std::string::npos) {
                    name = type.substr(0, slash) + ":" + type.substr(slash + 1);
                }
                const uint64_t flags =
                    variant.contains("baby") ? static_cast<uint64_t>(entity::flag::Baby) : 0;
                entities.AddEntity(id, uniqueId, name, at, pitch, yaw, yaw, flags, 1.0f, 0, 0, 0);
            }
            if (type == "fishing_hook") {
                entities.SetOwner(id, 1000);
            }
            if (const char* held = PERLIN_ENV("PERLIN_PREVIEW_HELD")) {
                entities.SetHeld(id, held);
            }
            if (variant == "aiming") {
                entities.SetHeld(id, "minecraft:bow");
                entities.SetTarget(id, -7);
                entities.SetFlagsExtended(id, entity::flag::FacingTargetToRangeAttack);
            }
            if (const char* armor = PERLIN_ENV("PERLIN_PREVIEW_ARMOR")) {
                static constexpr const char* parts[4] = {"helmet", "chestplate", "leggings", "boots"};
                for (int slot = 0; slot < 4; slot++) {
                    entities.SetArmor(id, slot, std::string("minecraft:") + armor + "_" + parts[slot]);
                }
            }
            if (const char* nameTag = PERLIN_ENV("PERLIN_PREVIEW_NAMETAG")) {
                entities.SetNameTag(id, nameTag);
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_SNEAK")) {
                entities.SetFlags(id, entity::flag::Sneaking);
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_SWIM")) {
                entities.SetFlags(id, entity::flag::Swimming | entity::flag::Sprinting);
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_GLIDE")) {
                entities.SetFlags(id, entity::flag::Gliding);
                entities.SetArmor(id, 1, "minecraft:elytra");
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_DEAD")) {
                entities.Die(id);
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_ENTITY_WALK") || PERLIN_ENV("PERLIN_PREVIEW_ENTITY_HEAD")) {
                posed.try_emplace(id);
            }
        }
    }

    void PreviewScene::poseEntities(const FrameContext& f, std::vector<entity::Entity>& frameEntities) {
        if (PERLIN_ENV("PERLIN_PREVIEW_RIDE") && frameEntities.size() >= 2) {
            std::ranges::sort(frameEntities, {}, &entity::Entity::runtimeId);
            frameEntities[1].vehicleUid = frameEntities[0].uniqueId;
        }
        const double seconds = std::chrono::duration<double>(f.frameStart - readyAt).count();
        const double stride = PERLIN_ENV("PERLIN_PREVIEW_ENTITY_WALK") ? std::sin(seconds * 1.5) * 1.5 : 0.0;
        const double direction = number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_WALK_DIR"), 0.0);
        const auto headTurn = static_cast<float>(number(PERLIN_ENV("PERLIN_PREVIEW_ENTITY_HEAD"), 0.0));
        for (entity::Entity& actor : frameEntities) {
            const auto start = posed.find(actor.runtimeId);
            if (start == posed.end()) {
                continue;
            }
            if (!start->second) {
                start->second = actor.pos;
            }
            const double yaw = glm::radians(static_cast<double>(actor.yaw) + direction);
            actor.pos = *start->second + glm::dvec3(-std::sin(yaw), 0.0, std::cos(yaw)) * stride;
            actor.headYaw = actor.yaw + headTurn * static_cast<float>(std::clamp(seconds - 0.5, 0.0, 1.0));
            const glm::dvec3 sent =
                actor.pos + glm::dvec3(0.0, actor.isItem ? entity::kItemMiddle : 0.0, 0.0);
            deps.entities.Move(actor.runtimeId, sent, actor.pitch, actor.yaw, actor.headYaw, true);
        }
    }

    void PreviewScene::aim(const Level& level, const LevelRenderer& levelRenderer) {
        const Camera& camera = deps.camera;
        deps.aimHit = Raycast(
            level, &levelRenderer.Blocks(), {},
            [](const entity::Entity&) {
                return glm::vec2(0.6f, 1.8f);
            },
            {camera.x, camera.y, camera.z}, glm::dvec3(camera.Direction()), 5.7, 0.0);
    }

    void PreviewScene::crackBlock() {
        const AimHit& hit = deps.aimHit;
        if (const char* stage = PERLIN_ENV("PERLIN_PREVIEW_CRACK");
            stage && hit.kind == AimHit::Kind::Block) {
            deps.localCrack = {true, hit.bx, hit.by, hit.bz, std::atoi(stage)};
        }
    }

    void PreviewScene::breakBlock(float dt, const Level& level) {
        const char* where = PERLIN_ENV("PERLIN_PREVIEW_BREAK");
        if (!where) {
            return;
        }
        sinceBreak += dt;
        glm::ivec3 at(0);
        if (sinceBreak <= 0.6 || std::sscanf(where, "%d,%d,%d", &at.x, &at.y, &at.z) != 3) {
            return;
        }
        sinceBreak = 0;
        if (const uint16_t block = level.GetBlock(at.x, at.y, at.z)) {
            deps.particles.Destroy(at.x, at.y, at.z, block);
        }
    }

    bool PreviewScene::capture(const FrameContext& f, const Stage& stage) {
        auto& [renderer, levelRenderer, loop] = stage;
        const char* shot = PERLIN_ENV("PERLIN_PREVIEW_SHOT");
        if (f.live || !loop.previewLevel || !shot || !*shot) {
            return false;
        }
        const size_t meshed = levelRenderer.MeshedChunks();
        if (framesSinceShot < 0) {
            if (meshed != meshedChunks) {
                meshedChunks = meshed;
                readyAt = f.frameStart;
            }
            const double wait = number(PERLIN_ENV("PERLIN_PREVIEW_WAIT"), 15.0);
            if (std::chrono::duration<double>(f.frameStart - readyAt).count() > wait) {
                renderer.RequestScreenshot(shot);
                framesSinceShot = 0;
            }
            return false;
        }
        if (++framesSinceShot <= 6) {
            return false;
        }
        Log("preview", "screenshot saved, meshed chunks {}", meshed);
        MeshProfilePrint();
        levelRenderer.PrintLoadProfile();
        if (const char* rounds = PERLIN_ENV("PERLIN_MESHBENCH")) {
            levelRenderer.BenchmarkMeshing(*loop.previewLevel, std::atoi(rounds));
        }
        return true;
    }

    bool PreviewScene::showsTouch(const FrameLoop& loop) const {
        return loop.preview && PERLIN_ENV("PERLIN_PREVIEW_TOUCH");
    }

    void PreviewScene::drawTouch(TouchState state, int width, int height, RenderContext& renderer) {
        state.editing |= PERLIN_ENV("PERLIN_PREVIEW_TOUCH_EDIT") != nullptr;
        touch.SetViewport(width, height);
        touch.SetState(state);
        if (PERLIN_ENV("PERLIN_PREVIEW_CIRCLE")) {
            if (!touchPressed) {
                touchPressed = true;
                touchInput.SetCaptured(true);
                touch.Update(touchInput);
                touch.FingerDown(touchInput, 1, static_cast<float>(width) * 0.62f,
                                 static_cast<float>(height) * 0.45f);
            }
            touch.Update(touchInput);
        }
        touch.Draw(renderer, true);
    }
}
