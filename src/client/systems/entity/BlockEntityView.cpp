#include "client/systems/entity/BlockEntityView.hpp"
#include "client/systems/entity/SignPlacement.hpp"

#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <tuple>

namespace perlin::entity {
    namespace {
        float BedYaw(int direction) {
            switch (direction & 3) {
            case 0:
                return 0.0f;
            case 1:
                return 90.0f;
            case 2:
                return 180.0f;
            default:
                return 270.0f;
            }
        }

        void BedStep(int direction, int& dx, int& dz) {
            switch (direction & 3) {
            case 0:
                dx = 0;
                dz = 1;
                break;
            case 1:
                dx = -1;
                dz = 0;
                break;
            case 2:
                dx = 0;
                dz = -1;
                break;
            default:
                dx = 1;
                dz = 0;
                break;
            }
        }

        float FacingYaw(int facing) {
            switch (facing) {
            case 2:
                return 180.0f;
            case 4:
                return 90.0f;
            case 5:
                return 270.0f;
            default:
                return 0.0f;
            }
        }

        const char* BannerPatternName(const std::string& code) {
            static const std::unordered_map<std::string, const char*> kNames = {
                {"bl", "square_bottom_left"},
                {"br", "square_bottom_right"},
                {"tl", "square_top_left"},
                {"tr", "square_top_right"},
                {"bs", "stripe_bottom"},
                {"ts", "stripe_top"},
                {"ls", "stripe_left"},
                {"rs", "stripe_right"},
                {"cs", "stripe_center"},
                {"ms", "stripe_middle"},
                {"drs", "stripe_downright"},
                {"dls", "stripe_downleft"},
                {"ss", "small_stripes"},
                {"cr", "cross"},
                {"sc", "straight_cross"},
                {"bt", "triangle_bottom"},
                {"tt", "triangle_top"},
                {"bts", "triangles_bottom"},
                {"tts", "triangles_top"},
                {"ld", "diagonal_left"},
                {"rd", "diagonal_up_right"},
                {"lud", "diagonal_up_left"},
                {"rud", "diagonal_right"},
                {"mc", "circle"},
                {"mr", "rhombus"},
                {"vh", "half_vertical"},
                {"hh", "half_horizontal"},
                {"vhr", "half_vertical_right"},
                {"hhb", "half_horizontal_bottom"},
                {"bo", "border"},
                {"cbo", "curly_border"},
                {"gra", "gradient"},
                {"gru", "gradient_up"},
                {"bri", "bricks"},
                {"glb", "globe"},
                {"cre", "creeper"},
                {"sku", "skull"},
                {"flo", "flower"},
                {"moj", "mojang"},
                {"pig", "piglin"},
                {"flw", "flow"},
                {"gus", "guster"}};
            const auto it = kNames.find(code);
            return it == kNames.end() ? nullptr : it->second;
        }

        void BannerLayers(const BlockEntity* be, BlockEntityDraw& d) {
            int base = 15;
            std::vector<std::pair<std::string, int>> layers;
            if (be) {
                if (be->base >= 0)
                    base = be->base;
                layers = be->patterns;
                if (be->bannerType == 1 && layers.empty()) {
                    base = 15;
                    layers = {{"mr", 6}, {"bs", 7}, {"cs", 8}, {"bo", 7},
                              {"ms", 0}, {"hh", 7}, {"mc", 7}, {"bo", 0}};
                }
            }
            d.color = 15 - std::clamp(base, 0, 15);
            for (const auto& [code, colour] : layers)
                if (const char* name = BannerPatternName(code))
                    d.patterns.emplace_back(std::string("textures/entity/banner/banner_") + name,
                                            15 - std::clamp(colour, 0, 15));
        }

        int FacingToGround(int facing) {
            switch (facing) {
            case 2:
                return 8;
            case 4:
                return 4;
            case 5:
                return 12;
            default:
                return 0;
            }
        }

        float CardinalYaw(const std::string& direction) {
            return direction == "north"  ? 180.0f
                   : direction == "west" ? 90.0f
                   : direction == "east" ? 270.0f
                                         : 0.0f;
        }

        using Model = BlockEntityModel;

        struct BlockEntityLook {
            enum class Kind : uint8_t {
                Bed,
                Chest,
                Banner,
                Skull,
                Statue,
                Conduit,
                Sign,
                ShulkerBox,
                DecoratedPot,
                Piston,
                PistonHead,
                MovingBlock,
                EndPortal,
                Beacon
            };
            Kind kind = Kind::Sign;
            Model model = Model::Chest;
            std::optional<Model> doubled{};
            bool wall = false, hanging = false;
            int color = -1;
            std::string texture{};
        };
        using Kind = BlockEntityLook::Kind;

        const std::unordered_map<std::string_view, BlockEntityLook> kLooks{
            {"bed", {.kind = Kind::Bed}},
            {"chest", {.kind = Kind::Chest, .model = Model::Chest, .doubled = Model::DoubleChest}},
            {"trapped_chest",
             {.kind = Kind::Chest, .model = Model::TrappedChest, .doubled = Model::DoubleTrappedChest}},
            {"ender_chest", {.kind = Kind::Chest, .model = Model::EnderChest}},
            {"standing_banner", {.kind = Kind::Banner, .model = Model::StandingBanner}},
            {"wall_banner", {.kind = Kind::Banner, .model = Model::WallBanner, .wall = true}},
            {"conduit", {.kind = Kind::Conduit, .model = Model::Conduit}},
            {"decorated_pot", {.kind = Kind::DecoratedPot}},
            {"piston", {.kind = Kind::Piston, .model = Model::PistonArm}},
            {"sticky_piston", {.kind = Kind::Piston, .model = Model::StickyPistonArm}},
            {"piston_arm_collision", {.kind = Kind::PistonHead}},
            {"sticky_piston_arm_collision", {.kind = Kind::PistonHead}},
            {"moving_block", {.kind = Kind::MovingBlock}},
            {"end_portal", {.kind = Kind::EndPortal}},
            {"beacon", {.kind = Kind::Beacon}},
            {"skeleton_skull", {.kind = Kind::Skull, .model = Model::SkeletonSkull}},
            {"wither_skeleton_skull", {.kind = Kind::Skull, .model = Model::WitherSkeletonSkull}},
            {"zombie_head", {.kind = Kind::Skull, .model = Model::ZombieHead}},
            {"player_head", {.kind = Kind::Skull, .model = Model::PlayerHead}},
            {"creeper_head", {.kind = Kind::Skull, .model = Model::CreeperHead}},
            {"dragon_head", {.kind = Kind::Skull, .model = Model::DragonHead}},
            {"piglin_head", {.kind = Kind::Skull, .model = Model::PiglinHead}},
        };

        Model Oxidized(Model fresh, std::string_view name) {
            const int stage = name.contains("oxidized")    ? 3
                              : name.contains("weathered") ? 2
                              : name.contains("exposed")   ? 1
                                                           : 0;
            return static_cast<Model>(static_cast<int>(fresh) + stage);
        }

        int DyeOf(std::string_view color) {
            static constexpr std::array<std::string_view, 16> kDyes{
                "white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
                "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
            const auto at = std::ranges::find(kDyes, color);
            return at == kDyes.end() ? -1 : static_cast<int>(at - kDyes.begin());
        }

        std::string SignTexture(std::string_view name) {
            if (name.ends_with("_hanging_sign"))
                return "textures/entity/" + std::string(name);
            for (const std::string_view kind : {"standing_sign", "wall_sign"})
                if (name.ends_with(kind))
                    name.remove_suffix(kind.size());
            if (name.empty())
                return "textures/entity/sign";
            const std::string wood(name.substr(0, name.size() - 1));
            static constexpr std::array<std::string_view, 7> kFirstWoods{
                "spruce", "birch", "jungle", "acacia", "darkoak", "crimson", "warped"};
            return std::ranges::contains(kFirstWoods, wood) ? "textures/entity/sign_" + wood
                                                            : "textures/entity/" + wood + "_sign";
        }

        BlockEntityLook LookOf(std::string_view name) {
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);
            if (const auto known = kLooks.find(name); known != kLooks.end())
                return known->second;
            if (name.ends_with("copper_chest"))
                return {.kind = Kind::Chest,
                        .model = Oxidized(Model::CopperChest, name),
                        .doubled = Oxidized(Model::DoubleCopperChest, name)};
            if (IsShulkerBox(name))
                return {.kind = Kind::ShulkerBox,
                        .model = Model::ShulkerBox,
                        .color = DyeOf(name.substr(0, name.size() - kShulkerBoxSuffix.size()))};
            if (name.contains("copper_golem_statue"))
                return {.kind = Kind::Statue, .model = Oxidized(Model::CopperGolem, name)};
            return {.wall = name.contains("wall_sign"),
                    .hanging = name.contains("hanging_sign"),
                    .texture = SignTexture(name)};
        }

        struct BlockEntityPlacer {
            const BlockEntityStore& store;
            const BlockPalette& palette;
            const BlockRegistry& blocks;
            const physics::ShulkerLidRules& shulkerLid;
            float partialTick;
            const glm::dvec3& camera;
            std::set<std::tuple<int, int, int>> beds{};
            BlockEntity be{}, neighbour{};

            float LidOf(int x, int y, int z, bool eases) const {
                const float progress = store.LidProgress(x, y, z, partialTick);
                return eases ? physics::EasedLid(progress) : progress;
            }

            // Each function returns false when another block draws this one.
            bool Bed(const SpecialBlock& s, BlockEntityDraw& d) {
                const int direction = blocks.StateInt(s.id, "direction", 0);
                const bool head = blocks.StateInt(s.id, "head_piece_bit", 0) != 0;
                int dx = 0, dz = 0;
                BedStep(direction, dx, dz);
                const int fx = head ? s.x - dx : s.x, fz = head ? s.z - dz : s.z;
                const int ox = head ? fx : fx + dx, oz = head ? fz : fz + dz;
                d.kind = BlockEntityDraw::Kind::Bed;
                d.origin = glm::dvec3(fx, s.y, fz);
                if (!BlockEntityInRange(d.kind, d.origin, camera))
                    return false;
                if (!beds.emplace(fx, s.y, fz).second)
                    return false;
                d.yaw = BedYaw(direction + 2);
                int color = -1;
                if (store.Get(s.x, s.y, s.z, be))
                    color = be.color;
                if (color < 0 && store.Get(ox, s.y, oz, be))
                    color = be.color;
                d.color = color < 0 ? 14 : color;
                return true;
            }

            bool Chest(const SpecialBlock& s, const BlockEntityLook& look, BlockEntityDraw& d) {
                std::string dir = blocks.StateString(s.id, "minecraft:cardinal_direction", "");
                if (dir.empty()) {
                    static const char* const kFacing[] = {"south", "south", "north", "south", "west", "east"};
                    dir = kFacing[std::clamp(blocks.StateInt(s.id, "facing_direction", 3), 0, 5)];
                }
                d.yaw = CardinalYaw(dir);
                const int rx = dir == "south" ? 1 : dir == "north" ? -1 : 0;
                const int rz = dir == "west" ? 1 : dir == "east" ? -1 : 0;
                const auto pairedWith = [&](int ox, int oz) {
                    return store.Get(ox, s.y, oz, neighbour) && neighbour.paired && neighbour.pairX == s.x &&
                           neighbour.pairZ == s.z;
                };
                bool left = false, right = false;
                if (store.Get(s.x, s.y, s.z, be) && be.paired) {
                    right = be.pairX == s.x + rx && be.pairZ == s.z + rz;
                    left = !right && be.pairX == s.x - rx && be.pairZ == s.z - rz;
                } else {
                    left = pairedWith(s.x - rx, s.z - rz);
                    right = !left && pairedWith(s.x + rx, s.z + rz);
                }
                if (left)
                    return false;
                const bool large = right && look.doubled;
                d.model = large ? *look.doubled : look.model;
                d.lid = LidOf(s.x, s.y, s.z, true);
                if (large)
                    d.lid = std::max(d.lid, LidOf(s.x + rx, s.y, s.z + rz, true));
                return true;
            }

            void ShulkerBox(const SpecialBlock& s, const BlockEntityLook& look, BlockEntityDraw& d) {
                d.face = palette.ShulkerBoxFace(s.id, store.Get(s.x, s.y, s.z, be) ? be.facing : -1);
                d.color = look.color;
                d.lid = LidOf(s.x, s.y, s.z, shulkerLid.eases);
            }

            void Banner(const SpecialBlock& s, const BlockEntityLook& look, BlockEntityDraw& d) {
                d.yaw =
                    look.wall
                        ? FacingYaw(blocks.StateInt(s.id, "facing_direction", 3))
                        : static_cast<float>(blocks.StateInt(s.id, "ground_sign_direction", 0) % 16) * 22.5f;
                BannerLayers(store.Get(s.x, s.y, s.z, be) ? &be : nullptr, d);
            }

            void Skull(const SpecialBlock& s, BlockEntityDraw& d) {
                const bool hasData = store.Get(s.x, s.y, s.z, be);
                if (hasData && be.skullType >= 0 && be.skullType <= static_cast<int>(Model::PiglinHead))
                    d.model = static_cast<Model>(be.skullType);
                if (hasData && d.model == Model::PlayerHead)
                    d.headTexture = be.headTexture;
                const int facing = blocks.StateInt(s.id, "facing_direction", 1);
                d.onWall = facing >= 2 && facing <= 5;
                d.yaw = d.onWall ? FacingYaw(facing) : hasData ? be.rotation : 0.0f;
            }

            void DecoratedPot(const SpecialBlock& s, BlockEntityDraw& d) {
                static constexpr float kTurns[] = {-90.0f, 180.0f, 90.0f, 0.0f};
                d.kind = BlockEntityDraw::Kind::DecoratedPot;
                d.yaw = kTurns[blocks.StateInt(s.id, "direction", 0) & 3];
                if (store.Get(s.x, s.y, s.z, be))
                    d.sherds = be.sherds;
            }

            bool Sign(const SpecialBlock& s, const BlockEntityLook& look, BlockEntityDraw& d) {
                d.kind = BlockEntityDraw::Kind::Sign;
                d.signTexture = look.texture;
                if (BlockEntityInRange(d.kind, d.origin, camera) && store.Get(s.x, s.y, s.z, be)) {
                    d.front = be.front.text;
                    d.back = be.back.text;
                    d.frontColor = be.front.color;
                    d.backColor = be.back.color;
                    d.frontGlow = be.front.glow;
                    d.backGlow = be.back.glow;
                }
                d.wall = look.wall;
                d.hanging = !look.wall && look.hanging;
                const int facing = blocks.StateInt(s.id, "facing_direction", 2);
                const bool hangs = d.hanging && blocks.StateInt(s.id, "hanging", 0) != 0;
                d.chainsMeet = hangs && blocks.StateInt(s.id, "attached_bit", 0) != 0;
                if (d.wall || (d.hanging && !hangs)) {
                    d.wall = true;
                    d.yaw = FacingYaw(facing);
                } else if (hangs && blocks.StateInt(s.id, "attached_bit", 0) == 0) {
                    d.yaw = SignModelYaw(FacingToGround(facing));
                } else {
                    d.yaw = SignModelYaw(blocks.StateInt(s.id, "ground_sign_direction", 0));
                }
                return true;
            }

            bool Place(const SpecialBlock& s, const BlockEntityLook& look, BlockEntityDraw& d) {
                d.kind = BlockEntityDraw::Kind::Model;
                d.model = look.model;
                d.origin = glm::dvec3(s.x, s.y, s.z);
                switch (look.kind) {
                case Kind::Bed:
                    return Bed(s, d);
                case Kind::Chest:
                    return Chest(s, look, d);
                case Kind::Banner:
                    Banner(s, look, d);
                    return true;
                case Kind::Skull:
                    Skull(s, d);
                    return true;
                case Kind::Statue:
                    d.yaw = CardinalYaw(blocks.StateString(s.id, "minecraft:cardinal_direction", "south"));
                    return true;
                case Kind::Conduit:
                    return true;
                case Kind::ShulkerBox:
                    ShulkerBox(s, look, d);
                    return true;
                case Kind::DecoratedPot:
                    DecoratedPot(s, d);
                    return true;
                case Kind::Sign:
                    return Sign(s, look, d);
                case Kind::Piston:
                    pistons.push_back({s, look.model});
                    return false;
                case Kind::PistonHead:
                    heads.emplace(s.x, s.y, s.z);
                    return false;
                case Kind::MovingBlock:
                    moving.push_back(s);
                    return false;
                case Kind::EndPortal:
                    d.kind = BlockEntityDraw::Kind::EndPortal;
                    return true;
                case Kind::Beacon:
                    d.kind = BlockEntityDraw::Kind::Beacon;
                    return true;
                }
                return false;
            }

            struct PistonPlace {
                SpecialBlock at;
                Model arm;
            };
            std::vector<PistonPlace> pistons{};
            std::set<std::tuple<int, int, int>> heads{};
            std::vector<SpecialBlock> moving{};

            float ArmOut(const SpecialBlock& s) const {
                if (const auto told = store.PistonArm(s.x, s.y, s.z, partialTick))
                    return *told;
                // Java says it with the block in front of the piston.
                const glm::ivec3 front =
                    glm::ivec3(s.x, s.y, s.z) + PistonWay(blocks.StateInt(s.id, "facing_direction", 1));
                return heads.contains({front.x, front.y, front.z}) ? 1.0f : 0.0f;
            }

            void MovedBlock(const SpecialBlock& s, std::vector<BlockEntityDraw>& out) {
                if (!store.Get(s.x, s.y, s.z, be) || !be.moving)
                    return;
                const BlockEntity::Moving& moved = *be.moving;
                BlockEntityDraw d;
                d.kind = BlockEntityDraw::Kind::MovingBlock;
                d.block = blocks.FindMatching(moved.name, moved.states);
                if (d.block == BlockRegistry::kAir)
                    return;
                d.origin = glm::dvec3(s.x, s.y, s.z);
                const auto piston = std::ranges::find_if(pistons, [&](const PistonPlace& p) {
                    return std::array{p.at.x, p.at.y, p.at.z} == moved.piston;
                });
                if (piston != pistons.end()) {
                    const glm::dvec3 way(PistonWay(blocks.StateInt(piston->at.id, "facing_direction", 1)));
                    d.origin += way * static_cast<double>(ArmOut(piston->at) - (moved.pushed ? 1.0f : 0.0f));
                }
                out.push_back(std::move(d));
            }

            // The arms and the blocks that they move need all the other blocks first.
            void Pistons(std::vector<BlockEntityDraw>& out) {
                for (const auto& [at, arm] : pistons) {
                    BlockEntityDraw d;
                    d.kind = BlockEntityDraw::Kind::Model;
                    d.model = arm;
                    d.origin = glm::dvec3(at.x, at.y, at.z);
                    d.face = blocks.StateInt(at.id, "facing_direction", 1);
                    d.lid = ArmOut(at);
                    out.push_back(std::move(d));
                }
                for (const SpecialBlock& s : moving)
                    MovedBlock(s, out);
            }
        };
    }

    void BuildBlockEntityDraws(const std::vector<SpecialBlock>& specials, const BlockEntityStore& store,
                               const BlockPalette& palette, const physics::ShulkerLidRules& shulkerLid,
                               float partialTick, const glm::dvec3& camera,
                               std::vector<BlockEntityDraw>& out) {
        BlockEntityPlacer placer{store, palette, palette.Registry(), shulkerLid, partialTick, camera};
        std::optional<uint16_t> known;
        BlockEntityLook look;
        for (const SpecialBlock& s : specials) {
            if (known != s.id) {
                known = s.id;
                look = LookOf(palette.Registry().Name(s.id));
            }
            if (look.kind != Kind::Bed && look.kind != Kind::Sign && look.kind != Kind::Beacon &&
                !BlockEntityInRange(BlockEntityDraw::Kind::Model, glm::dvec3(s.x, s.y, s.z), camera))
                continue;
            BlockEntityDraw d;
            if (placer.Place(s, look, d))
                out.push_back(std::move(d));
        }
        placer.Pistons(out);
    }
}
