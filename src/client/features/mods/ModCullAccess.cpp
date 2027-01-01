#include "client/features/mods/ModCullState.hpp"
#include "client/features/mods/ModVisualState.hpp"

#include "client/systems/renderer/LevelRenderer.hpp"
#include "world/level/block/Blocks.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace perlin {
    using abi::Op;
    using abi::Status;
    using mods::CallContext;
    using mods::cull::Box;

    namespace {
        constexpr uint32_t kMaxListed = 4096;
        constexpr uint32_t kMaxSections = 16384;
        constexpr int kMaxSectionRadius = 64;

        abi::CullBox ToAbi(const Box& box) {
            return {box.lo.x, box.lo.y, box.lo.z, box.hi.x, box.hi.y, box.hi.z};
        }

        std::vector<glm::ivec3> ToCells(const std::vector<abi::CullCell>& cells) {
            std::vector<glm::ivec3> out;
            out.reserve(cells.size());
            for (const auto& cell : cells)
                out.emplace_back(cell.x, cell.y, cell.z);
            return out;
        }

        // The nearest `limit` entries by `distance`, nearest first.
        template <class T> void KeepNearest(std::vector<std::pair<double, T>>& found, size_t limit) {
            const auto nearer = [](const auto& a, const auto& b) {
                return a.first < b.first;
            };
            if (found.size() > limit) {
                std::ranges::nth_element(found, found.begin() + static_cast<std::ptrdiff_t>(limit), nearer);
                found.resize(limit);
            }
            std::ranges::stable_sort(found, nearer);
        }
    }

    void ModHost::ModCullState::Merge() {
        auto next = std::make_shared<Hidden>();
        next->actors = mods::cull::MergeActors(actors);
        blocks.Each([&](const std::string&, const std::vector<glm::ivec3>& cells) {
            next->blocks.insert(cells.begin(), cells.end());
        });
        sections.Each([&](const std::string&, const std::vector<glm::ivec3>& cells) {
            next->sections.insert(cells.begin(), cells.end());
        });
        sectionsChanged = sectionsChanged || next->sections != hidden->sections;
        hidden = std::move(next);
    }

    void ModHost::ModCullState::PublishSections(RenderContext* renderer) {
        if (!renderer || (!sectionsChanged && (sectionsOwner == renderer || hidden->sections.empty())))
            return;
        renderer->SetHiddenSections(
            std::vector<glm::ivec3>(hidden->sections.begin(), hidden->sections.end()));
        sectionsChanged = false;
        sectionsOwner = renderer;
    }

    void ModHost::ModCullState::Drop(const std::string& plugin) {
        std::lock_guard lock(mutex);
        const bool a = actors.Drop(plugin), b = blocks.Drop(plugin), c = sections.Drop(plugin);
        if (a || b || c)
            Merge();
    }

    void ModHost::ModCullState::Pump(ModHost& host, GameSession* live) {
        const auto now = mods::OverrideNow();
        {
            std::lock_guard lock(mutex);
            const int in = live ? live->World().DimensionId() : -1;
            bool changed = false;
            if (live != world || in != dimension) {
                world = live;
                dimension = in;
                const bool a = actors.Clear(), b = blocks.Clear(), c = sections.Clear();
                changed = a || b || c;
                sight.Clear();
            }
            const bool a = actors.Expire(now), b = blocks.Expire(now), c = sections.Expire(now);
            if (changed || a || b || c)
                Merge();
            if (!host.modLevel) {
                view.valid = false;
                frame.actorCount = 0;
                frame.blocks.clear();
            }
            // The held sections would make every later block change copy them.
            if (!sight.Empty() && std::chrono::steady_clock::now() - sightUsed > std::chrono::seconds(2)) {
                sight.Clear();
                frame.measure = false;
            }
        }
        // Plugins that stopped give up their lists.
        if (std::chrono::steady_clock::now() >= nextSweep) {
            nextSweep = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
            std::set<std::string> owners;
            const auto note = [&](const std::string& plugin, const auto&) {
                owners.insert(plugin);
            };
            {
                std::lock_guard lock(mutex);
                actors.Each(note);
                blocks.Each(note);
                sections.Each(note);
            }
            host.visualArea->Owners(owners);
            if (!owners.empty()) {
                for (const auto& info : host.deps.manager.List())
                    if (info.state == "running" || info.state == "loading")
                        owners.erase(info.name);
                for (const auto& owner : owners)
                    host.DropModCull(owner);
            }
        }
        std::lock_guard lock(mutex);
        PublishSections(host.deps.renderer.get());
    }

    Status ModHost::ModCullState::TestBoxes(ModHost& host, const abi::CullBoxesTestRequest& in,
                                            abi::CullBoxesTestResponse& out) {
        if (in.boxes.size() > kMaxListed || !std::isfinite(in.maxDistance) || in.maxDistance < 0)
            return Status::BadArguments;
        std::vector<Box> boxes;
        boxes.reserve(in.boxes.size());
        for (const auto& b : in.boxes)
            if (!boxes.emplace_back(glm::dvec3(b.minX, b.minY, b.minZ), glm::dvec3(b.maxX, b.maxY, b.maxZ))
                     .Valid())
                return Status::BadArguments;
        std::lock_guard lock(mutex);
        if (!host.modLevel || !view.valid)
            return Status::Unavailable;
        out.visible.assign(boxes.size(), 1);
        if (in.frustum)
            for (size_t i = 0; i < boxes.size(); ++i)
                out.visible[i] = view.Touches(boxes[i]);
        const auto library = host.deps.levelRenderer ? host.deps.levelRenderer->LiveBlocks() : nullptr;
        if (!in.occlusion || !library || !library->Ready())
            return Status::Ok;
        // What is not drawn hides nothing.
        const auto shown = hidden;
        sight.Begin(*host.modLevel, library, [shown](const glm::ivec3& cell) {
            return shown->sections.contains(cell);
        });
        sightUsed = std::chrono::steady_clock::now();
        frame.measure = true;
        mods::cull::Sight eye(view.eye, sight);
        for (size_t i = 0; i < boxes.size(); ++i)
            if (out.visible[i] && !(in.maxDistance > 0 && boxes[i].Distance(view.eye) > in.maxDistance))
                out.visible[i] = eye.Visible(boxes[i]);
        return Status::Ok;
    }

    void ModHost::ModCullState::Register(ModHost& host) {
        auto& scope = host.scope;
        scope.Register(Op::CullViewGet, [this, &host](CallContext&, abi::Reader&, abi::Writer& w) {
            std::lock_guard lock(mutex);
            if (!host.modLevel || !view.valid)
                return Status::Unavailable;
            w.write(abi::CullView{view.eye.x, view.eye.y, view.eye.z, view.planes, view.renderDistance});
            return Status::Ok;
        });
        scope.Register(Op::CullActorsGet, [this, &host](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::CullActorsGetRequest>();
            if (!r.Ok() || !std::isfinite(in.radius) || in.radius < 0 || !in.limit || in.limit > kMaxListed)
                return Status::BadArguments;
            std::lock_guard lock(mutex);
            if (!host.modLevel || !view.valid)
                return Status::Unavailable;
            std::vector<std::pair<double, const entity::PluginCull::ActorRecord*>> found;
            for (size_t i = 0; i < frame.actorCount; ++i) {
                const auto& actor = frame.actors[i];
                const double distance = Box{actor.lo, actor.hi}.Distance(view.eye);
                if (!actor.self && (in.radius == 0 || distance <= in.radius))
                    found.emplace_back(distance, &actor);
            }
            KeepNearest(found, in.limit);
            abi::CullActorsGetResponse out;
            out.actors.reserve(found.size());
            for (const auto& [distance, actor] : found) {
                const Box box{actor->lo, actor->hi};
                out.actors.push_back({actor->id, actor->type, ToAbi(box), static_cast<float>(distance),
                                      actor->player, view.Touches(box), actor->drawn, actor->hidden});
            }
            w.write(out);
            return Status::Ok;
        });
        scope.Register(Op::CullBoxesTest, [this, &host](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::CullBoxesTestRequest>();
            if (!r.Ok())
                return Status::BadArguments;
            abi::CullBoxesTestResponse out;
            const Status status = TestBoxes(host, in, out);
            if (status == Status::Ok)
                w.write(out);
            return status;
        });
        scope.Register(Op::CullActorsSet, [this, &host](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            auto in = r.read<abi::CullActorsSetRequest>();
            if (!r.Ok() || in.hidden.size() > kMaxListed || in.ticks < 0)
                return Status::BadArguments;
            std::lock_guard lock(mutex);
            if (!host.modLevel)
                return Status::Unavailable;
            if (in.hidden.empty())
                actors.Drop(ctx.plugin);
            else
                actors.Set(ctx.plugin, {std::move(in.hidden), in.nameTags}, Until(in.ticks));
            Merge();
            return Status::Ok;
        });
        scope.Register(Op::CullBlockEntitiesGet, [this, &host](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::CullBlockEntitiesGetRequest>();
            if (!r.Ok() || !std::isfinite(in.radius) || in.radius < 0 || !in.limit || in.limit > kMaxListed)
                return Status::BadArguments;
            std::lock_guard lock(mutex);
            if (!host.modLevel || !view.valid)
                return Status::Unavailable;
            std::vector<std::pair<double, const entity::PluginCull::BlockRecord*>> found;
            for (const auto& block : frame.blocks) {
                const double distance = Box{block.lo, block.hi}.Distance(view.eye);
                if (in.radius == 0 || distance <= in.radius)
                    found.emplace_back(distance, &block);
            }
            KeepNearest(found, in.limit);
            abi::CullBlockEntitiesGetResponse out;
            out.blockEntities.reserve(found.size());
            for (const auto& [distance, block] : found) {
                const glm::ivec3& at = block->cell;
                out.blockEntities.push_back(
                    {{at.x, at.y, at.z},
                     BlockRegistry::Instance().Name(host.modLevel->GetBlock(at.x, at.y, at.z)),
                     ToAbi({block->lo, block->hi}),
                     block->drawn,
                     block->hidden});
            }
            w.write(out);
            return Status::Ok;
        });
        const auto setCells = [this, &host](mods::cull::Leases<std::vector<glm::ivec3>> ModCullState::* list,
                                            CallContext& ctx, const std::vector<abi::CullCell>& cells,
                                            size_t limit, int32_t ticks) {
            if (cells.size() > limit || ticks < 0)
                return Status::BadArguments;
            std::lock_guard lock(mutex);
            if (!host.modLevel)
                return Status::Unavailable;
            if (cells.empty())
                (this->*list).Drop(ctx.plugin);
            else
                (this->*list).Set(ctx.plugin, ToCells(cells), Until(ticks));
            Merge();
            return Status::Ok;
        };
        scope.Register(Op::CullBlockEntitiesSet, [setCells](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::CullBlockEntitiesSetRequest>();
            return r.Ok() ? setCells(&ModCullState::blocks, ctx, in.hidden, kMaxListed, in.ticks)
                          : Status::BadArguments;
        });
        scope.Register(Op::CullSectionsSet, [setCells](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto in = r.read<abi::CullSectionsSetRequest>();
            return r.Ok() ? setCells(&ModCullState::sections, ctx, in.hidden, kMaxSections, in.ticks)
                          : Status::BadArguments;
        });
        scope.Register(Op::CullSectionsGet, [this, &host](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto in = r.read<abi::CullSectionsGetRequest>();
            if (!r.Ok() || in.radius < 0 || in.radius > kMaxSectionRadius || !in.limit ||
                in.limit > kMaxSections)
                return Status::BadArguments;
            std::lock_guard lock(mutex);
            if (!host.modLevel || !view.valid || !host.deps.renderer)
                return Status::Unavailable;
            const glm::ivec3 centre(glm::floor(view.eye / 16.0));
            std::vector<std::pair<double, abi::CullSection>> found;
            host.deps.renderer->VisitTerrainSections(
                centre.x, centre.z, in.radius, [&](const glm::ivec3& cell, bool drawn, bool hides) {
                    const glm::dvec3 lo = glm::dvec3(cell) * 16.0;
                    found.emplace_back(Box{lo, lo + 16.0}.Distance(view.eye),
                                       abi::CullSection{{cell.x, cell.y, cell.z}, drawn, hides});
                });
            KeepNearest(found, in.limit);
            abi::CullSectionsGetResponse out;
            out.sections.reserve(found.size());
            for (const auto& entry : found)
                out.sections.push_back(entry.second);
            w.write(out);
            return Status::Ok;
        });
        scope.Register(Op::CullStatsGet, [this, &host](CallContext&, abi::Reader&, abi::Writer& w) {
            std::lock_guard lock(mutex);
            if (!host.modLevel || !view.valid)
                return Status::Unavailable;
            if (!stats) {
                abi::CullStats s;
                for (size_t i = 0; i < frame.actorCount; ++i)
                    if (const auto& actor = frame.actors[i]; !actor.self) {
                        ++s.actors;
                        s.actorsDrawn += actor.drawn;
                        s.actorsHidden += actor.hidden;
                    }
                for (const auto& block : frame.blocks) {
                    ++s.blockEntities;
                    s.blockEntitiesDrawn += block.drawn;
                    s.blockEntitiesHidden += block.hidden;
                }
                if (host.deps.renderer)
                    host.deps.renderer->VisitTerrainSections(0, 0, -1,
                                                             [&](const glm::ivec3&, bool drawn, bool hides) {
                                                                 ++s.sections;
                                                                 s.sectionsDrawn += drawn;
                                                                 s.sectionsHidden += hides;
                                                             });
                stats = s;
            }
            w.write(*stats);
            return Status::Ok;
        });
    }

    void ModHost::SetupModCull() {
        cullArea = std::make_shared<ModCullState>();
        cullArea->Register(*this);
        visualArea = std::make_shared<ModVisualState>();
        visualArea->Register(*this);
    }

    void ModHost::PumpModCull(GameSession* live) {
        cullArea->Pump(*this, live);
        visualArea->Pump(*this, live);
    }

    void ModHost::DropModCull(const std::string& plugin) {
        cullArea->Drop(plugin);
        visualArea->Drop(plugin);
    }

    void ModHost::NoteCullView(const Frustum& frustum, const glm::vec3& eye, int renderDistance) {
        auto& state = *cullArea;
        std::lock_guard lock(state.mutex);
        state.PublishSections(deps.renderer.get());
        state.stats.reset();
        state.view.eye = eye;
        state.view.SetPlanes(frustum.planes);
        state.view.renderDistance = renderDistance;
        state.view.valid = modLevel != nullptr;
    }

    void ModHost::PrepareModCull(entity::EntityRenderer::FrameIn& in) {
        auto& frame = cullArea->frame;
        frame.actor = nullptr;
        frame.blockEntity = nullptr;
        if (!deps.manager.HasPlugins()) {
            frame.actorCount = 0;
            frame.blocks.clear();
            return;
        }
        std::shared_ptr<const ModCullState::Hidden> hidden;
        {
            std::lock_guard lock(cullArea->mutex);
            hidden = cullArea->hidden;
        }
        if (!hidden->sections.empty())
            in.behindBlocks = nullptr; // what is not drawn hides nothing
        const mods::Visuals& look = visualArea->now;
        frame.armor = look.show.armor;
        frame.signText = look.show.signsText;
        frame.nameTagRange = look.limits.nameTagDistance;
        in.nametags = in.nametags && look.show.nameTags;
        in.blobShadows = in.blobShadows && look.show.entityShadows;
        if (look.limits.entityDistance >= 0)
            in.maxDistance = look.limits.entityDistance;
        if (look.itemPhysics)
            in.itemTune = {look.itemPhysics->speed, look.itemPhysics->scale, look.itemPhysics->bounce};
        if (look.hurtFlash) {
            in.hurtSeconds = static_cast<float>(look.hurtFlash->durationMs) / 1000.0f;
            in.hurtArmor = look.hurtFlash->armor;
        }
        const bool filtered = !look.show.droppedItems || !look.show.itemFrames || !look.hiddenTypes.empty() ||
                              !look.hiddenActors.empty();
        // `look` stays as it is until the frame is over.
        if (!hidden->actors.empty() || filtered)
            frame.actor = [hidden, filtered, &look](const entity::Entity& e) {
                using enum entity::PluginCull::Actor;
                if (filtered && ((e.isItem && !look.show.droppedItems) || look.hiddenTypes.contains(e.type) ||
                                 look.hiddenActors.contains(e.runtimeId) ||
                                 (!look.show.itemFrames && e.type.ends_with("item_frame"))))
                    return Hide;
                const auto found = hidden->actors.find(e.runtimeId);
                return found == hidden->actors.end() ? Draw : found->second ? HideModel : Hide;
            };
        const float range = look.limits.blockEntityDistance;
        if (!hidden->blocks.empty() || range >= 0 || !look.show.blockEntities)
            frame.blockEntity = [hidden, range, none = !look.show.blockEntities,
                                 eye = in.camera](const glm::ivec3& cell) {
                return none || hidden->blocks.contains(cell) ||
                       (range >= 0 && glm::distance(glm::dvec3(cell) + 0.5, eye) > range);
            };
        in.pluginCull = &frame;
    }
}
