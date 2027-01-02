#include "client/features/mods/ModHost.hpp"
#include "client/features/mods/ModTiming.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>

namespace perlin {
    namespace {

        constexpr size_t kMaxLinesPerPlugin = 20000;

        // False for infinity and NaN too.
        bool InWorld(const glm::dvec3& at) {
            constexpr double edge = 3.2e7;
            return std::abs(at.x) <= edge && std::abs(at.y) <= edge && std::abs(at.z) <= edge;
        }

        void AddBoxLines(std::vector<entity::EntityRenderer::FrameIn::ModLine>& out, const abi::WorldBox& b) {
            const glm::dvec3 lo(std::min(b.x0, b.x1), std::min(b.y0, b.y1), std::min(b.z0, b.z1));
            const glm::dvec3 hi(std::max(b.x0, b.x1), std::max(b.y0, b.y1), std::max(b.z0, b.z1));
            const glm::dvec3 c[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z},
                                     {lo.x, lo.y, hi.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z},
                                     {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
            static const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                                             {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (const auto& e : edges)
                out.push_back({c[e[0]], c[e[1]], b.color, b.width});
        }
    }

    void ModHost::SetupModAdvanced() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        scope.Register(Op::CameraControl, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::CameraControlState s = r.read<abi::CameraControlState>();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modAdv.mutex);
            modAdv.camera = s;
            modAdv.cameraUntil = mods::OverrideExpiry(s.ticks);
            return Status::Ok;
        });

        scope.Register(Op::CameraState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::CameraInfo info;
            const glm::vec3 eye = deps.camera.EyePosition();
            info.x = eye.x;
            info.y = eye.y;
            info.z = eye.z;
            info.yaw = deps.camera.yaw - 90.0f;
            info.pitch = -deps.camera.pitch;
            info.fov = deps.camera.fov;
            info.aspect = deps.camera.aspect;
            info.nearPlane = deps.camera.nearPlane;
            info.farPlane = deps.camera.farPlane;
            info.perspective = static_cast<int32_t>(deps.camera.mode);
            {
                std::lock_guard lock(modAdv.mutex);
                info.viewProjection = modAdv.viewProjection;
            }
            w.write(info);
            return Status::Ok;
        });

        scope.Register(Op::WorldToScreen, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const abi::WorldPoint p = r.read<abi::WorldPoint>();
            if (!r.Ok())
                return Status::BadArguments;
            std::array<float, 16> m;
            {
                std::lock_guard lock(modAdv.mutex);
                m = modAdv.viewProjection;
            }
            const glm::mat4 vp = glm::make_mat4(m.data());
            const glm::vec4 clip = vp * glm::vec4(static_cast<float>(p.x), static_cast<float>(p.y),
                                                  static_cast<float>(p.z), 1.0f);
            abi::ScreenPoint out;
            if (clip.w > 0.0001f) {
                const float nx = clip.x / clip.w, ny = clip.y / clip.w;
                float x = nx * 0.5f + 0.5f, y = 0.5f - ny * 0.5f;
                if (const UiArea area = deps.renderer ? deps.renderer->CurrentUiArea() : UiArea{}; area.w) {
                    int width = 0, height = 0;
                    deps.renderer->FramebufferSize(width, height);
                    x = (x * static_cast<float>(width) - area.x) / area.w;
                    y = (y * static_cast<float>(height) - area.y) / area.h;
                }
                out.x = x * static_cast<float>(modGuiW);
                out.y = y * static_cast<float>(modGuiH);
                out.depth = clip.w;
                out.visible = std::abs(nx) <= 1.0f && std::abs(ny) <= 1.0f;
            }
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::PlayerMotion, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::MotionRequest m = r.read<abi::MotionRequest>();
            if (!r.Ok() || !std::isfinite(m.x) || !std::isfinite(m.y) || !std::isfinite(m.z))
                return Status::BadArguments;
            if (std::abs(m.x) > 64.0 || std::abs(m.y) > 64.0 || std::abs(m.z) > 64.0)
                return Status::BadArguments;
            deps.player.ModMotion(m.add, m.x, m.y, m.z, m.axisX, m.axisY, m.axisZ);
            return Status::Ok;
        });

        scope.Register(Op::PlayerTeleport, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::TeleportRequest t = r.read<abi::TeleportRequest>();
            if (!r.Ok() || !InWorld({t.x, t.y, t.z}))
                return Status::BadArguments;
            deps.player.ModTeleport(t.x, t.y, t.z, t.keepVelocity);
            return Status::Ok;
        });

        scope.Register(Op::PlayerSetLook, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::LookSet l = r.read<abi::LookSet>();
            if (!r.Ok() || !std::isfinite(l.x) || !std::isfinite(l.y) || !std::isfinite(l.z))
                return Status::BadArguments;
            const glm::dvec3 d(l.x, l.y, l.z);
            if (glm::dot(d, d) < 1e-12)
                return Status::BadArguments;
            std::lock_guard lock(modAdv.mutex);
            modAdv.lookDir = glm::normalize(d);
            modAdv.lookTaken = true;
            return Status::Ok;
        });

        scope.Register(Op::PlayerModelPose, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::ModelPose p = r.read<abi::ModelPose>();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modAdv.mutex);
            modAdv.pose = p;
            modAdv.poseUntil = mods::OverrideExpiry(p.ticks);
            return Status::Ok;
        });

        scope.Register(Op::WorldLines, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const abi::WorldLines in = r.read<abi::WorldLines>();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modAdv.mutex);
            auto& set = modAdv.lines[ctx.plugin];
            set.until = mods::OverrideExpiry(in.ticks);
            set.lines.clear();
            for (const abi::WorldLine& l : in.lines) {
                if (set.lines.size() >= kMaxLinesPerPlugin)
                    break;
                if (!InWorld({l.x1, l.y1, l.z1}) || !InWorld({l.x2, l.y2, l.z2}))
                    continue;
                set.lines.push_back(
                    {{l.x1, l.y1, l.z1}, {l.x2, l.y2, l.z2}, l.color, std::clamp(l.width, 0.1f, 16.0f)});
            }
            return Status::Ok;
        });

        scope.Register(Op::WorldBoxes, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const abi::WorldBoxes in = r.read<abi::WorldBoxes>();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modAdv.mutex);
            auto& set = modAdv.lines[ctx.plugin];
            set.until = mods::OverrideExpiry(in.ticks);
            set.lines.clear();
            for (abi::WorldBox b : in.boxes) {
                if (set.lines.size() + 12 > kMaxLinesPerPlugin)
                    break;
                if (!InWorld({b.x0, b.y0, b.z0}) || !InWorld({b.x1, b.y1, b.z1}))
                    continue;
                b.width = std::clamp(b.width, 0.1f, 16.0f);
                AddBoxLines(set.lines, b);
            }
            return Status::Ok;
        });

        scope.Register(Op::ClientBlockGet, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const abi::BlockQuery q = r.read<abi::BlockQuery>();
            if (!r.Ok() || q.name.empty() || q.name.size() > 128 || q.states.size() > 32)
                return Status::BadArguments;
            const std::string name = !q.name.contains(':') ? "minecraft:" + q.name : q.name;
            BlockPalette& palette = BlockPalette::Instance();
            abi::BlockQueryResult out;
            const size_t count = palette.Registry().Size();
            for (size_t local = 1; local < count && !out.found; local++) {
                const uint16_t id = static_cast<uint16_t>(local);
                if (palette.Registry().Name(id) != name)
                    continue;
                const bool match = std::ranges::all_of(q.states, [&](const auto& wanted) {
                    const StateValue* value = palette.Registry().State(id, wanted.first);
                    return value && StateText(*value) == wanted.second;
                });
                if (match) {
                    out.found = true;
                    out.runtimeId = static_cast<uint32_t>(palette.RuntimeId(id));
                }
            }
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::ClientBlockSet, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::ClientBlockEdits in = r.read<abi::ClientBlockEdits>();
            if (!r.Ok() || in.edits.size() > 100000)
                return Status::BadArguments;
            if (!modLevel)
                return Status::Unavailable;
            auto edits = std::make_shared<std::vector<abi::ClientBlockEdit>>(in.edits);
            scope.PostMain([this, edits] {
                if (!modLevel)
                    return;
                BlockPalette& palette = BlockPalette::Instance();
                for (const abi::ClientBlockEdit& e : *edits)
                    modLevel->SetBlock(e.x, e.y, e.z,
                                       palette.InternRuntime(static_cast<int32_t>(e.runtimeId)));
            });
            return Status::Ok;
        });

        scope.Register(Op::PacketDrop, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const abi::PacketDropRequest in = r.read<abi::PacketDropRequest>();
            if (!r.Ok() || in.ids.size() > 4096)
                return Status::BadArguments;
            std::lock_guard lock(modAdv.mutex);
            (in.outgoing ? modAdv.outDrops : modAdv.drops)[ctx.plugin] = {mods::OverrideExpiry(in.ticks),
                                                                          in.ids};
            return Status::Ok;
        });

        scope.Register(Op::PacketInject, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const uint32_t id = r.get<uint32_t>();
            std::vector<uint8_t> body = r.bytes();
            if (!r.Ok() || r.Remaining() || id > 0x3ff || body.size() > 8u * 1024u * 1024u)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            return modLive->InjectModPacket(id, body) ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::PacketCapture, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const auto request = r.read<abi::PacketCaptureRequest>();
            if (!r.Ok() || r.Remaining() || request.ticks < 0 || request.ticks > 200 ||
                request.incoming.size() > 1024 || request.outgoing.size() > 1024)
                return Status::BadArguments;
            if (!modLive || modLive->Observers().replayMode)
                return Status::Unavailable;
            return modLive->Observers().capture.Configure(ctx.plugin, request.incoming, request.outgoing,
                                                          request.ticks)
                       ? Status::Ok
                       : Status::Failed;
        });

        scope.Register(Op::PacketPeek, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            if (!modLive || modLive->Observers().replayMode)
                return Status::Unavailable;
            auto head = modLive->Observers().capture.Peek(ctx.plugin);
            auto& packet = head.packet;
            w.write(abi::HeldPacket{packet.token,
                                    head.ageUs,
                                    head.pending,
                                    head.overflow,
                                    {packet.id, packet.outgoing, std::move(packet.body)}});
            return Status::Ok;
        });

        scope.Register(Op::PacketResolve, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            auto request = r.read<abi::PacketResolveRequest>();
            if (!r.Ok() || r.Remaining() || !request.token || request.action > 2 || request.id > 1023 ||
                request.body.size() > (1u << 20) ||
                (request.action != 2 && (request.id || !request.body.empty())))
                return Status::BadArguments;
            if (!modLive || modLive->Observers().replayMode)
                return Status::Unavailable;
            auto packet = modLive->Observers().capture.Take(ctx.plugin, request.token);
            if (!packet)
                return Status::Failed;
            if (request.action == 0)
                return Status::Ok;
            if (request.action == 2) {
                packet->id = request.id;
                packet->body = std::move(request.body);
            }
            const bool ok = packet->outgoing ? modLive->SendRaw(packet->id, packet->body)
                                             : modLive->InjectModPacket(packet->id, packet->body);
            return ok ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::PacketCounters, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            std::vector<abi::PacketCount> list;
            for (const auto& [id, n] : modLive->Stats().PacketCounts())
                list.push_back({id, static_cast<uint32_t>(n)});
            w.write(list);
            return Status::Ok;
        });
    }

    void ModHost::ApplyModCamera(float& fov, glm::mat4& viewEffect) {
        const auto now = mods::OverrideNow();
        ShakeModCamera(viewEffect);
        {
            std::lock_guard detachLock(modRev2.mutex);
            if (modRev2.detachActive && now < modRev2.detachUntil) {
                if (modRev2.detach.fov > 0.0f)
                    fov = std::clamp(modRev2.detach.fov, 1.0f, 170.0f);
                if (modRev2.detach.roll != 0.0f)
                    viewEffect = glm::rotate(glm::mat4(1.0f), glm::radians(modRev2.detach.roll),
                                             glm::vec3(0.0f, 0.0f, 1.0f)) *
                                 viewEffect;
            }
        }
        std::lock_guard lock(modAdv.mutex);
        if (now < modAdv.cameraUntil) {
            const abi::CameraControlState& c = modAdv.camera;
            if (c.fovSet > 0.0f)
                fov = std::clamp(c.fovSet, 1.0f, 170.0f);
            fov = std::clamp(fov + c.fovAdd, 1.0f, 170.0f);
            glm::mat4 extra(1.0f);
            if (c.roll != 0.0f)
                extra = glm::rotate(extra, glm::radians(c.roll), glm::vec3(0.0f, 0.0f, 1.0f));
            if (c.pitchAdd != 0.0f)
                extra = glm::rotate(extra, glm::radians(-c.pitchAdd), glm::vec3(1.0f, 0.0f, 0.0f));
            if (c.yawAdd != 0.0f)
                extra = glm::rotate(extra, glm::radians(c.yawAdd), glm::vec3(0.0f, 1.0f, 0.0f));
            extra = glm::translate(extra, glm::vec3(-c.offsetX, -c.offsetY, -c.offsetZ));
            viewEffect = extra * viewEffect;
        }
        modAdv.frameLines.clear();
        for (auto it = modAdv.lines.begin(); it != modAdv.lines.end();) {
            if (now >= it->second.until) {
                it = modAdv.lines.erase(it);
                continue;
            }
            modAdv.frameLines.insert(modAdv.frameLines.end(), it->second.lines.begin(),
                                     it->second.lines.end());
            ++it;
        }
        const auto collectPacketDrops = [now](auto& rules, std::vector<uint32_t>& packetIds) {
            for (auto it = rules.begin(); it != rules.end();) {
                const auto& [expires, ids] = it->second;
                if (now >= expires) {
                    it = rules.erase(it);
                    continue;
                }
                packetIds.insert(packetIds.end(), ids.begin(), ids.end());
                ++it;
            }
        };
        std::vector<uint32_t> incoming;
        collectPacketDrops(modAdv.drops, incoming);
        std::vector<uint32_t> outgoing;
        collectPacketDrops(modAdv.outDrops, outgoing);
        if (deps.session) {
            deps.session->Observers().SetDroppedPackets(std::move(incoming));
            deps.session->Observers().SetDroppedOutgoing(std::move(outgoing));
        }
    }
}
