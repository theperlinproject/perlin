#include "client/systems/mods/ModInternal.hpp"
#include "util/Log.hpp"
#include <cstdlib>
#include <cstring>

namespace perlin::mods {
    void ModManager::Register(abi::Op op, OpHandler handler, ScopeId scope) {
        std::unique_lock lock(opsMutex);
        ops[static_cast<uint32_t>(op)] = {std::move(handler), abi::PermissionOf(op), scope};
    }

    void ModManager::RefreshGrabs() {
        bool mouse = false, keyboard = false;
        for (const auto& mod : mods)
            if (mod->loaded && !mod->revoked && !mod->stuck) {
                const uint8_t g = mod->reg.grab.load();
                mouse = mouse || (g & 1);
                keyboard = keyboard || (g & 2);
            }
        grabMouse = mouse;
        grabKeyboard = keyboard;
    }

    abi::Status ModManager::InvokeOp(abi::Op op, CallContext& ctx, abi::Reader& reader, abi::Writer& writer) {
        std::shared_lock lock(opsMutex);
        return InvokeOpLocked(op, ctx, reader, writer);
    }

    abi::Status ModManager::InvokeOpLocked(abi::Op op, CallContext& ctx, abi::Reader& reader,
                                           abi::Writer& writer) {
        const auto it = ops.find(static_cast<uint32_t>(op));
        if (it == ops.end())
            return abi::Status::UnknownOp;
        if ((ctx.permissions & it->second.permissions) != it->second.permissions)
            return abi::Status::Denied;
        return it->second.handler(ctx, reader, writer);
    }

    int32_t ModManager::HostCall(Plugin& mod, uint32_t op, const uint8_t* in, uint32_t inLen, uint8_t* out,
                                 uint32_t outCap) {
        std::lock_guard gateLock(mod.gate);
        if (mod.revoked)
            return INT32_MIN;
        CallContext ctx{mod.name, mod.permissions, mod.storage, &mod, mod.apiRevision};
        if (op == static_cast<uint32_t>(abi::Op::AudioVoiceStart) && outCap < sizeof(uint64_t))
            return -(abi::kNeedMoreBase + static_cast<int32_t>(sizeof(uint64_t)));
        // The apply batch has a fixed-size reply; reject undersized buffers before
        // invoking any operation so the SDK's resize/retry cannot repeat mutations.
        if (op == static_cast<uint32_t>(abi::Op::BatchApply)) {
            if (inLen < 4 || inLen > abi::kGfxMaxBytes)
                return static_cast<int32_t>(abi::Status::BadArguments);
            uint32_t count = 0;
            std::memcpy(&count, in, sizeof(count));
            if (count > 64)
                return static_cast<int32_t>(abi::Status::BadArguments);
            const uint32_t needed = 4 + count * 4;
            if (outCap < needed)
                return -(abi::kNeedMoreBase + static_cast<int32_t>(needed));
        }
        abi::Reader reader(in, inLen);
        abi::Writer writer;
        static const bool wireCheck = std::getenv("PERLIN_MOD_WIRE_CHECK") != nullptr;
        const auto opId = static_cast<abi::Op>(op);
        if (wireCheck && !abi::host::RequestMatchesSchema(opId, {in, inLen}))
            Log("mods", "wire check: {} sent {} bytes to {} that do not match the schema", mod.name, inLen,
                abi::NameOf(opId));
        const bool profile = mod.profileEnabled.load(std::memory_order_relaxed) &&
                             opId != abi::Op::PluginProfileGet && opId != abi::Op::PluginProfileReset &&
                             opId != abi::Op::PluginProfileEnable;
        const auto started = profile ? Clock::now() : Clock::time_point{};
        const abi::Status status = InvokeOp(static_cast<abi::Op>(op), ctx, reader, writer);
        if (profile) {
            mod.hostCalls.fetch_add(1, std::memory_order_relaxed);
            mod.hostNanos.fetch_add(
                static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count()),
                std::memory_order_relaxed);
            mod.requestBytes.fetch_add(inLen, std::memory_order_relaxed);
            if (status == abi::Status::Ok && writer.Size() <= outCap)
                mod.responseBytes.fetch_add(writer.Size(), std::memory_order_relaxed);
        }
        if (status != abi::Status::Ok)
            return static_cast<int32_t>(status);
        if (wireCheck && !abi::host::ResponseMatchesSchema(opId, {writer.Data(), writer.Size()}))
            Log("mods", "wire check: the host answered {} with {} bytes that do not match the schema",
                abi::NameOf(opId), writer.Size());
        return Reply(abi::Status::Ok, writer, out, outCap);
    }

}
