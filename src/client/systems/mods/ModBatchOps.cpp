#include "client/systems/mods/ModInternal.hpp"
#include <algorithm>
#include <array>
#include <span>

namespace perlin::mods {
    namespace {
        using abi::Op;
        using abi::Status;
        constexpr std::array reads{Op::ApiInfo,
                                   Op::Capabilities,
                                   Op::Meta,
                                   Op::Clock,
                                   Op::PlayerState,
                                   Op::PlayerEffects,
                                   Op::PlayerLook,
                                   Op::Inventory,
                                   Op::WorldState,
                                   Op::Block,
                                   Op::Region,
                                   Op::Raycast,
                                   Op::Aim,
                                   Op::FindBlocks,
                                   Op::ChunkLoaded,
                                   Op::BlockNames,
                                   Op::BlockProps,
                                   Op::BlockEntityData,
                                   Op::DisplayName,
                                   Op::BreakProgress,
                                   Op::Entities,
                                   Op::EntityById,
                                   Op::PlayerList,
                                   Op::Options,
                                   Op::OptionGet,
                                   Op::Screen,
                                   Op::Translate,
                                   Op::PerspectiveGet,
                                   Op::ResourcePacks,
                                   Op::InputDown,
                                   Op::InputActions,
                                   Op::MousePosition,
                                   Op::ServerCommands,
                                   Op::ChatHistory,
                                   Op::TitleState,
                                   Op::GfxDisplay,
                                   Op::SettingGet,
                                   Op::SettingList,
                                   Op::ModList,
                                   Op::CameraState,
                                   Op::WorldToScreen,
                                   Op::ClientBlockGet,
                                   Op::PacketCounters,
                                   Op::WindowState,
                                   Op::ScoreboardGet,
                                   Op::BossbarList,
                                   Op::ItemInfo,
                                   Op::ItemNames,
                                   Op::ConnectionStats,
                                   Op::CameraDetachGet,
                                   Op::BlockRemapState,
                                   Op::HandState,
                                   Op::ContentList,
                                   Op::ReplayResult,
                                   Op::ReplayStatus,
                                   Op::ReplayTimelineGet,
                                   Op::LocalActorGet,
                                   Op::LocalActorList,
                                   Op::ClientHeadless,
                                   Op::GfxLayerGet,
                                   Op::GfxLayerList,
                                   Op::GfxUsageGet,
                                   Op::ResourceLayerList,
                                   Op::ResourceLayerRead,
                                   Op::ResourceLayerFiles,
                                   Op::ServiceList,
                                   Op::PluginProfileGet,
                                   Op::RuntimeAssetsList,
                                   Op::AudioVoiceList,
                                   Op::AudioMixerGet,
                                   Op::ScreenReplaceList,
                                   Op::PostEffectGet,
                                   Op::PostEffectAvailable};
        constexpr std::array writes{Op::GfxSubmit,
                                    Op::GfxClear,
                                    Op::GfxTextureUpdate,
                                    Op::GfxTextureDestroy,
                                    Op::GfxLayerConfigure,
                                    Op::GfxLayerPatchVertices,
                                    Op::GfxLayerPatchCommands,
                                    Op::UiSubmit,
                                    Op::UiClear,
                                    Op::InputGrab,
                                    Op::InputOverride,
                                    Op::PerspectiveSet,
                                    Op::Look,
                                    Op::CameraControl,
                                    Op::CameraDetach,
                                    Op::PlayerModelPose,
                                    Op::PlayerSetLook,
                                    Op::WorldLines,
                                    Op::WorldBoxes,
                                    Op::HudElementSet,
                                    Op::DebugLines,
                                    Op::FogSet,
                                    Op::ScreenTint,
                                    Op::EntityRenderOverride,
                                    Op::WorldMeshClear,
                                    Op::EntityMeshClear,
                                    Op::FrameLimit,
                                    Op::SlotOverlay,
                                    Op::SlotOverlayClear,
                                    Op::ClientTime,
                                    Op::ClientWeather,
                                    Op::ViewModel,
                                    Op::BlockOutline,
                                    Op::EntityBonePose,
                                    Op::EntityBonePoseClear,
                                    Op::AnimationStyleSet,
                                    Op::LocalActorUpdate,
                                    Op::LocalActorRemove,
                                    Op::LocalActorMove,
                                    Op::LocalActorVariableSet,
                                    Op::LocalActorVariableRemove,
                                    Op::AudioVoiceUpdate,
                                    Op::AudioVoiceSeek,
                                    Op::AudioVoiceStop,
                                    Op::ScreenCloseCustom};
        bool ReadEnvelope(abi::Reader& r, std::vector<abi::HostBatchCall>& calls, size_t limit) {
            if (r.Remaining() > limit)
                return false;
            const uint32_t count = r.get<uint32_t>();
            if (!r.Ok() || count > 64)
                return false;
            calls.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                auto call = r.read<abi::HostBatchCall>();
                if (!r.Ok())
                    return false;
                calls.push_back(std::move(call));
            }
            return r.Remaining() == 0;
        }
        template <class Ops> bool Allowed(Op op, const Ops& ops) {
            return std::ranges::find(ops, op) != ops.end();
        }
    }
    void ModManager::RegisterBatchOps() {
        Register(Op::BatchRead, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            std::vector<abi::HostBatchCall> calls;
            if (!ReadEnvelope(r, calls, 1u << 20))
                return Status::BadArguments;
            // Account for the status and byte-array length of every result first.
            size_t remaining = (4u << 20) - 4 - 8 * calls.size();
            w.put<uint32_t>(static_cast<uint32_t>(calls.size()));
            for (auto& call : calls) {
                const auto op = static_cast<Op>(call.operation);
                abi::Writer response;
                Status status = Status::Denied;
                if (Allowed(op, reads)) {
                    if (!abi::host::RequestMatchesSchema(op, call.request))
                        status = Status::BadArguments;
                    else {
                        abi::Reader reader(call.request.data(), call.request.size());
                        status = InvokeOpLocked(op, ctx, reader, response);
                    }
                }
                if (response.Size() > remaining)
                    status = Status::Failed;
                if (status != Status::Ok)
                    response.Clear();
                remaining -= response.Size();
                w.put(status).bytes(response.Data(), response.Size());
            }
            return Status::Ok;
        });
        Register(Op::BatchApply, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            std::vector<abi::HostBatchCall> calls;
            if (!ReadEnvelope(r, calls, abi::kGfxMaxBytes))
                return Status::BadArguments;
            w.put<uint32_t>(static_cast<uint32_t>(calls.size()));
            for (auto& call : calls) {
                const auto op = static_cast<Op>(call.operation);
                Status status = Status::Denied;
                if (Allowed(op, writes)) {
                    if (!abi::host::RequestMatchesSchema(op, call.request))
                        status = Status::BadArguments;
                    else {
                        abi::Reader reader(call.request.data(), call.request.size());
                        abi::Writer ignored;
                        status = InvokeOpLocked(op, ctx, reader, ignored);
                    }
                }
                w.put(status);
            }
            return Status::Ok;
        });
        Handle<Op::BatchSupported>([this](CallContext&) {
            abi::BatchSupportedResponse result;
            for (auto op : reads)
                if (ops.contains(static_cast<uint32_t>(op)) &&
                    !declaredOnly.contains(static_cast<uint32_t>(op)))
                    result.reads.push_back(static_cast<uint32_t>(op));
            for (auto op : writes)
                if (ops.contains(static_cast<uint32_t>(op)) &&
                    !declaredOnly.contains(static_cast<uint32_t>(op)))
                    result.writes.push_back(static_cast<uint32_t>(op));
            return result;
        });
    }
}
