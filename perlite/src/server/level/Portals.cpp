#include "server/level/Portals.hpp"
#include "server/level/BetaPortalSite.hpp"
#include <random>

#include "network/session/Session.hpp"
#include "server/level/Dimensions.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/WorldSpawn.hpp"
#include "server/player/PlayerList.hpp"
#include "server/player/Presence.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/end/DragonFight.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <utility>

namespace perlin::server {
    namespace {
        constexpr double kEye = 1.62;
        constexpr int kLargest = 21;

        const std::string& NameOf(const BlockWorld& blocks, const BlockPos& at) {
            return bedrock::Blocks::Get().NameOf(blocks.Read(at).value_or(BlockRegistry::kAir));
        }
        bool Obsidian(const BlockWorld& blocks, const BlockPos& at) {
            return NameOf(blocks, at) == "minecraft:obsidian";
        }
        bool Air(const BlockWorld& blocks, const BlockPos& at) {
            return blocks.Read(at).value_or(BlockRegistry::kAir) == BlockRegistry::kAir;
        }
        bool Hollow(const BlockWorld& blocks, const BlockPos& at) {
            const std::string& n = NameOf(blocks, at);
            return Air(blocks, at) || n == "minecraft:fire" || n == "minecraft:soul_fire" ||
                   n == "minecraft:portal";
        }
        // Something to put a portal on.
        bool Ground(const BlockWorld& blocks, const BlockPos& at) {
            const std::string& n = NameOf(blocks, at);
            return !Air(blocks, at) && n != "minecraft:lava" && n != "minecraft:water" &&
                   n != "minecraft:flowing_lava" && n != "minecraft:flowing_water" && n != "minecraft:fire";
        }

        double Distance(const BlockPos& a, const BlockPos& b, double heightWeight) {
            return std::hypot(a.x - b.x, a.z - b.z) + std::abs(a.y - b.y) * heightWeight;
        }

        double PortalDistance(const BlockPos& a, const BlockPos& b, bool beta) {
            if (!beta)
                return Distance(a, b, 0.01);
            const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return dx * dx + dy * dy + dz * dz;
        }

        // Where a nether portal at the player's feet leads.
        BlockPos Across(const Session& who) {
            const int to = who.DimensionId() == kNether ? kOverworld : kNether;
            const double scale = to == kNether ? 1.0 / 8.0 : 8.0;
            return BlockPos::Containing(to, who.X() * scale, who.Y() - kEye, who.Z() * scale);
        }
    }

    Portals::Portals(LevelBlocks& blocks, const BlockRuleTable& table, Dimensions& dimensions,
                     const PlayerList& players, const GameRules& rules, const WorldSpawn& spawn,
                     DragonFight& fight, Presence& presence)
        : blocks(blocks), table(table), dimensions(dimensions), players(players), rules(rules), spawn(spawn),
          fight(fight), presence(presence) {}

    bool Portals::IsPortal(const BlockPos& at) const {
        return NameOf(blocks, at) == "minecraft:portal";
    }

    std::optional<Portals::Frame> Portals::Measure(const BlockPos& inside, int axis) const {
        if (!Hollow(blocks, inside))
            return std::nullopt;
        Frame frame{inside, axis, 0, 0};
        for (int i = 0; i < kLargest && Hollow(blocks, frame.corner.Down()); i++)
            frame.corner = frame.corner.Down();
        const auto onFloor = [&](const BlockPos& at) {
            return Hollow(blocks, at) && Obsidian(blocks, at.Down());
        };
        if (!onFloor(frame.corner))
            return std::nullopt;
        for (int i = 0; !Obsidian(blocks, frame.Inside(-1, 0)); i++) {
            if (i == kLargest || !onFloor(frame.Inside(-1, 0)))
                return std::nullopt;
            frame.corner = frame.Inside(-1, 0);
        }
        for (; !Obsidian(blocks, frame.Inside(frame.width, 0)); frame.width++)
            if (frame.width == kLargest || !onFloor(frame.Inside(frame.width, 0)))
                return std::nullopt;
        const auto row = [&](int up, bool (*matches)(const BlockWorld&, const BlockPos&)) {
            for (int across = 0; across < frame.width; across++)
                if (!matches(blocks, frame.Inside(across, up)))
                    return false;
            return true;
        };
        for (; !row(frame.height, Obsidian); frame.height++)
            if (frame.height == kLargest || !row(frame.height, Hollow) ||
                !Obsidian(blocks, frame.Inside(-1, frame.height)) ||
                !Obsidian(blocks, frame.Inside(frame.width, frame.height)))
                return std::nullopt;
        if (dimensions.Beta() && (frame.width != 2 || frame.height != 3))
            return std::nullopt;
        if (frame.width < 2 || frame.height < 3)
            return std::nullopt;
        return frame;
    }

    bool Portals::Light(const BlockPos& at) {
        if (IsPortal(at))
            return false;
        for (int axis = 0; axis < 2 && at.dimension != kEnd; axis++)
            if (const auto frame = Measure(at, axis)) {
                Fill(*frame);
                return true;
            }
        return false;
    }

    void Portals::Fill(const Frame& frame) {
        const uint16_t portal = bedrock::Blocks::Get().IdWith(
            "minecraft:portal", {{"portal_axis", std::string(frame.axis == 0 ? "x" : "z")}});
        changing = true;
        for (int up = 0; up < frame.height; up++)
            for (int across = 0; across < frame.width; across++)
                blocks.Write(frame.Inside(across, up), portal);
        changing = false;
        std::erase_if(frames, [&](const Frame& f) {
            return f.corner == frame.corner;
        });
        frames.push_back(frame);
    }

    bool Portals::Stands(const BlockPos& inside) const {
        const std::string* axis =
            bedrock::Blocks::Get().Text(blocks.Read(inside).value_or(BlockRegistry::kAir), "portal_axis");
        const auto frame = Measure(inside, axis && *axis == "z" ? 1 : 0);
        if (!frame)
            return false;
        for (int up = 0; up < frame->height; up++)
            for (int across = 0; across < frame->width; across++)
                if (!IsPortal(frame->Inside(across, up)))
                    return false;
        return true;
    }

    void Portals::Collapse(const BlockPos& inside) {
        changing = true;
        std::vector<BlockPos> open{inside};
        while (!open.empty()) {
            const BlockPos here = open.back();
            open.pop_back();
            if (!IsPortal(here))
                continue;
            blocks.Write(here, BlockRegistry::kAir);
            for (int face = 0; face < 6; face++)
                open.push_back(here.Beside(face));
        }
        changing = false;
        std::erase_if(frames, [&](const Frame& f) {
            return f.corner.dimension == inside.dimension &&
                   std::abs(f.corner.x - inside.x) <= kLargest + 1 &&
                   std::abs(f.corner.z - inside.z) <= kLargest + 1 && blocks.Read(f.corner) &&
                   !IsPortal(f.corner);
        });
    }

    void Portals::OnBlockChanged(const BlockChange& change) {
        if (changing)
            return;
        if (table[change.after].Is(BlockRules::Fire) && !table[change.before].Is(BlockRules::Fire)) {
            Light(change.at);
            return;
        }
        const BlockRules& before = table[change.before];
        if (!before.Is(BlockRules::Obsidian) && !before.Is(BlockRules::NetherPortal))
            return;
        for (int face = 0; face < 6; face++)
            if (const BlockPos beside = change.at.Beside(face); IsPortal(beside) && !Stands(beside))
                Collapse(beside);
    }

    void Portals::BuildEndPlatform() {
        ChunkManager& end = dimensions.World(kEnd);
        for (int cx = 5; cx <= 7; cx++)
            for (int cz = -1; cz <= 0; cz++)
                end.Load({cx, cz});
        const uint16_t obsidian = BlockCatalog::Instance().DefaultBlock("obsidian");
        for (int x = 98; x <= 102; x++)
            for (int z = -2; z <= 2; z++)
                for (int y = 48; y <= 51; y++)
                    blocks.Write({kEnd, x, y, z}, y == 48 ? obsidian : BlockRegistry::kAir);
    }

    // A new portal near the place: on free ground when there is some, else on a small platform.
    Portals::Frame Portals::Build(const BlockPos& nearby) {
        const int dimension = nearby.dimension;
        const DimensionRange range = RangeOf(dimension);
        const bool nether = dimension == kNether;
        const bool classic = dimensions.Beta();
        const int top = (classic || nether) ? 122 : range.MaxY() - 6;
        const int bottom = (classic || nether) ? 1 : range.minY + 1;
        ChunkManager& world = dimensions.World(dimension);
        for (int cx = (nearby.x - 16) >> 4; cx <= (nearby.x + 16) >> 4; cx++)
            for (int cz = (nearby.z - 16) >> 4; cz <= (nearby.z + 16) >> 4; cz++)
                world.Load({cx, cz});
        if (classic) {
            static thread_local std::mt19937 random{std::random_device{}()};
            const auto site = FindBetaPortalSite(
                nearby.x, nearby.y, nearby.z, random() & 3,
                [&](int x, int y, int z) {
                    const auto* c = world.Column(x >> 4, z >> 4);
                    return c && c->Get(x & 15, y, z & 15) == BlockRegistry::kAir;
                },
                [&](int x, int y, int z) {
                    return Ground(blocks, {dimension, x, y, z});
                });
            const Frame frame{{dimension, site.x, site.y, site.z}, site.axis, 2, 3};
            const auto obsidian = BlockCatalog::Instance().DefaultBlock("obsidian");
            if (site.platform)
                for (int d = -1; d <= 1; ++d)
                    for (int w = 0; w < 2; ++w)
                        for (int h = -1; h <= 2; ++h)
                            blocks.Write(frame.Inside(w, h).Offset(d, 0, 0),
                                         h < 0 ? obsidian : BlockRegistry::kAir);
            for (int w = -1; w <= 2; ++w)
                for (int h = -1; h <= 3; ++h)
                    if (w == -1 || w == 2 || h == -1 || h == 3)
                        blocks.Write(frame.Inside(w, h), obsidian);
            Fill(frame);
            return frame;
        }
        const auto fits = [&](const BlockPos& at) {
            for (int w = -1; w <= 2; w++)
                if (!Ground(blocks, at.Offset(w, -1, 0)))
                    return false;
            for (int w = -1; w <= 2; w++)
                for (int h = 0; h <= 4; h++)
                    if (!Air(blocks, at.Offset(w, h, 0)))
                        return false;
            return true;
        };
        std::optional<BlockPos> best;
        for (int r = 0; r <= 16 && !best; r++)
            for (int x = nearby.x - r; x <= nearby.x + r; x++)
                for (int z = nearby.z - r; z <= nearby.z + r; z++) {
                    if (std::max(std::abs(x - nearby.x), std::abs(z - nearby.z)) != r)
                        continue;
                    BlockPos at{dimension, x, top, z};
                    while (at.y >= bottom && !fits(at))
                        at.y--;
                    if (at.y >= bottom &&
                        (!best || Distance(at, nearby, 0.25) < Distance(*best, nearby, 0.25)))
                        best = at;
                }
        const uint16_t obsidian = BlockCatalog::Instance().DefaultBlock("obsidian");
        if (!best) {
            best = BlockPos{dimension, nearby.x,
                            std::clamp(nearby.y, std::max(bottom + 1, nether && !classic ? 32 : 70), top - 2),
                            nearby.z};
            for (int w = -1; w <= 2; w++)
                for (int d = -1; d <= 1; d++)
                    for (int h = -1; h <= 3; h++)
                        blocks.Write(best->Offset(w, h, d), h < 0 ? obsidian : BlockRegistry::kAir);
        }
        for (int w = -1; w <= 2; w++)
            for (int h = -1; h <= 3; h++)
                if (w == -1 || w == 2 || h == -1 || h == 3)
                    blocks.Write(best->Offset(w, h, 0), obsidian);
        const Frame frame{*best, 0, 2, 3};
        Fill(frame);
        return frame;
    }

    // The nearest portal block of the loaded chunks, and the portal it belongs to.
    std::optional<Portals::Frame> Portals::Search(const BlockPos& nearby, int reach) {
        ChunkManager& world = dimensions.World(nearby.dimension);
        const DimensionRange range = RangeOf(nearby.dimension);
        for (int cx = (nearby.x >> 4) - 1; cx <= (nearby.x >> 4) + 1; cx++)
            for (int cz = (nearby.z >> 4) - 1; cz <= (nearby.z >> 4) + 1; cz++)
                world.Load({cx, cz});
        const auto& all = bedrock::Blocks::Get();
        const uint16_t kind = all.Kind("minecraft:portal");
        const auto isPortal = [&](uint16_t block) {
            return block != BlockRegistry::kAir && all.IsKind(block, kind);
        };
        if (!dimensions.Beta())
            reach = std::min(reach, 48); // farther portals are found through the remembered ones
        std::optional<BlockPos> best;
        for (int cx = (nearby.x - reach) >> 4; cx <= (nearby.x + reach) >> 4; cx++)
            for (int cz = (nearby.z - reach) >> 4; cz <= (nearby.z + reach) >> 4; cz++) {
                const ChunkColumn* column = world.Column(cx, cz);
                for (int s = 0; column && s < range.SectionCount(); s++) {
                    const int section = range.FirstSection() + s;
                    const ChunkSection& cells = column->SectionAt(section);
                    if (!cells.MayContain(isPortal))
                        continue;
                    for (int cell = 0; cell < kCells; cell++) {
                        if (!isPortal(cells.Block(cell)))
                            continue;
                        const BlockPos at{nearby.dimension, cx * 16 + (cell & 15),
                                          kMinY + section * 16 + (cell >> 8), cz * 16 + ((cell >> 4) & 15)};
                        if (dimensions.Beta() && IsPortal(at.Down()))
                            continue;
                        if (!best || PortalDistance(at, nearby, dimensions.Beta()) <
                                         PortalDistance(*best, nearby, dimensions.Beta()))
                            best = at;
                    }
                }
            }
        if (!best)
            return std::nullopt;
        Frame frame{*best, 0, 1, 1};
        while (IsPortal(frame.corner.Down()))
            frame.corner = frame.corner.Down();
        frame.axis = IsPortal(frame.Inside(-1, 0)) || IsPortal(frame.Inside(1, 0)) ? 0 : 1;
        while (IsPortal(frame.Inside(-1, 0)))
            frame.corner = frame.Inside(-1, 0);
        while (frame.width < kLargest && IsPortal(frame.Inside(frame.width, 0)))
            frame.width++;
        while (frame.height < kLargest && IsPortal(frame.Inside(0, frame.height)))
            frame.height++;
        return frame;
    }

    std::optional<Portals::Frame> Portals::Known(const BlockPos& nearby, int reach) {
        while (true) {
            auto best = frames.end();
            for (auto f = frames.begin(); f != frames.end(); ++f)
                if (f->corner.dimension == nearby.dimension && std::abs(f->corner.x - nearby.x) <= reach &&
                    std::abs(f->corner.z - nearby.z) <= reach &&
                    (best == frames.end() || PortalDistance(f->corner, nearby, dimensions.Beta()) <
                                                 PortalDistance(best->corner, nearby, dimensions.Beta())))
                    best = f;
            if (best == frames.end())
                return std::nullopt;
            dimensions.World(nearby.dimension).Load(best->corner.Chunk());
            if (IsPortal(best->corner))
                return *best;
            // It went out unseen. The next nearest may still stand.
            frames.erase(best);
        }
    }

    bool Portals::TargetReady(const Session& who, bool toEnd) {
        ChunkPos low{5, -1}, high{7, 0}; // the end's platform
        int to = kEnd;
        if (!toEnd) {
            const BlockPos at = Across(who);
            to = at.dimension;
            const int margin = dimensions.Beta() ? 18 : 16;
            low = at.Offset(-margin, 0, -margin).Chunk();
            high = at.Offset(margin, 0, margin).Chunk();
        } else if (who.DimensionId() == kEnd) {
            return true;
        }
        ChunkManager& world = dimensions.World(to);
        bool ready = true;
        for (int cx = low.x; cx <= high.x; cx++)
            for (int cz = low.z; cz <= high.z; cz++)
                if (!world.Column(cx, cz)) {
                    world.Request({cx, cz}, true);
                    ready = false;
                }
        return ready;
    }

    void Portals::TravelToEnd(Session& who) {
        if (who.DimensionId() != kEnd) {
            BuildEndPlatform();
            presence.Move(who, kEnd, 100.5, 49.0 + kEye, 0.5);
            return;
        }
        if (fight.FirstExit(who))
            who.ShowCredits();
        presence.Move(who, kOverworld, spawn.x + 0.5, spawn.y + kEye, spawn.z + 0.5);
    }

    void Portals::Travel(Session& who) {
        BlockPos nearby = Across(who);
        const DimensionRange range = RangeOf(nearby.dimension);
        const int reach = nearby.dimension == kNether && !dimensions.Beta() ? 16 : 128;
        auto target = Known(nearby, reach);
        if (!target && (target = Search(nearby, reach)))
            frames.push_back(*target);
        if (!target) {
            nearby.y = std::clamp(nearby.y, range.minY + 2, range.MaxY() - 8);
            target = Build(nearby);
        }
        const double middle = target->width / 2.0;
        const BlockPos& corner = target->corner;
        who.portalCooldown = 1;
        presence.Move(who, nearby.dimension, corner.x + (target->axis == 0 ? middle : 0.5),
                      corner.y + kEye + (dimensions.Beta() ? 0.5 : 0.0),
                      corner.z + (target->axis == 0 ? 0.5 : middle));
    }

    void Portals::Tick() {
        for (Session* s : players.InGame())
            if (!s->Dead() && !s->Spectator() && !s->ChangingDimension())
                Stand(*s);
    }

    void Portals::Stand(Session& who) {
        const int dimension = who.DimensionId();
        const BlockPos feet = BlockPos::Containing(dimension, who.X(), who.Y() - kEye, who.Z());
        const ChunkManager* world = dimensions.Loaded(dimension);
        if (!world || !world->Column(feet.x >> 4, feet.z >> 4))
            return;
        const std::string& lower = NameOf(blocks, feet);
        const std::string& upper = NameOf(blocks, feet.Up());
        const auto in = [&](std::string_view name) {
            return lower == name || upper == name;
        };
        if (dimension == kEnd &&
            (in("minecraft:end_gateway") || NameOf(blocks, feet.Down()) == "minecraft:end_gateway")) {
            if (std::exchange(who.portalCooldown, 1) == 0)
                fight.EnterGateway(who, feet.x, feet.y, feet.z);
            return;
        }
        const bool nether = in("minecraft:portal"),
                   end = who.Rules().endDimension && in("minecraft:end_portal");
        if (dimensions.Beta()) {
            const bool charged = who.betaPortal.Tick(nether);
            // Keep the destination resident while charging, including brief exits.
            who.portalTicks = who.betaPortal.charge > 0 ? 1 : 0;
            if (nether && !who.betaPortal.cooldown && TargetReady(who, false) && charged) {
                who.betaPortal.Arrive();
                who.portalTicks = 0;
                Travel(who);
            }
            return;
        }
        if (!nether && !end) {
            who.portalTicks = 0;
            who.portalCooldown = 0;
            return;
        }
        if (who.portalCooldown > 0 || (nether && !end && dimension == kEnd))
            return;
        const int delay = rules.Value("playersnetherportaldefaultdelay");
        const int needed = end || who.Creative() ? 1 : delay > 0 ? delay : 80;
        who.portalTicks = std::min(who.portalTicks + 1, needed + 200);
        if (!TargetReady(who, end) || who.portalTicks < needed)
            return;
        who.portalTicks = 0;
        if (end) {
            who.portalCooldown = 1;
            TravelToEnd(who);
        } else {
            Travel(who);
        }
    }

    // One portal per line: dimension x y z axis width height.
    void Portals::Load(const std::string& directory) {
        std::ifstream in(std::filesystem::path(directory) / "portals.txt");
        Frame f;
        while (in >> f.corner.dimension >> f.corner.x >> f.corner.y >> f.corner.z >> f.axis >> f.width >>
               f.height)
            if (f.corner.dimension >= 0 && f.corner.dimension < kDimensionCount && f.width > 0 &&
                f.height > 0)
                frames.push_back(f);
    }

    void Portals::Save(const std::string& directory) const {
        const std::filesystem::path path = std::filesystem::path(directory) / "portals.txt";
        std::ofstream out(path.string() + ".tmp", std::ios::trunc);
        for (const Frame& f : frames)
            out << f.corner.dimension << ' ' << f.corner.x << ' ' << f.corner.y << ' ' << f.corner.z << ' '
                << f.axis << ' ' << f.width << ' ' << f.height << '\n';
        out.close();
        std::error_code ec;
        std::filesystem::rename(path.string() + ".tmp", path, ec);
    }
}
