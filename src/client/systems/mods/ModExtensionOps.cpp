#include "client/systems/mods/ModInternal.hpp"
#include <algorithm>
namespace perlin::mods {
    void ModManager::RegisterExtensionOps() {
        using abi::Op;
        using abi::Status;
        const auto valid = [](const std::string& s) {
            return !s.empty() && s.size() <= 128 && std::ranges::all_of(s, [](unsigned char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       c == ':' || c == '.' || c == '_' || c == '-' || c == '/';
            });
        };
        Register(Op::ServicePublish, [this, valid](CallContext& ctx, abi::Reader& in, abi::Writer&) {
            const auto req = in.read<abi::PluginService>();
            if (!in.Ok() || in.Remaining() != 0 || !valid(req.name) || !valid(req.channel) || !req.version ||
                req.description.size() > 512)
                return Status::BadArguments;
            std::lock_guard lock(mutex);
            auto& services = static_cast<Plugin*>(ctx.user)->reg.services;
            if (!services.contains(req.name) && services.size() >= 32)
                return Status::Failed;
            services[req.name] = req;
            return Status::Ok;
        });
        Handle<Op::ServiceRemove>([this](CallContext& ctx, const abi::ServiceRemoveRequest& req) {
            std::lock_guard lock(mutex);
            return static_cast<Plugin*>(ctx.user)->reg.services.erase(req.name) ? Status::Ok
                                                                                : Status::NotFound;
        });
        Handle<Op::ServiceList>([this](CallContext&, const abi::ServiceListRequest& req) {
            abi::ServiceListResponse out;
            std::lock_guard lock(mutex);
            for (const auto& mod : mods)
                if (mod->loaded && !mod->revoked) {
                    for (const auto& [name, service] : mod->reg.services)
                        if (req.name.empty() || req.name == name) {
                            if (out.services.size() >= 1024)
                                return out;
                            out.services.push_back({mod->name, service});
                        }
                }
            return out;
        });
        Handle<Op::PluginProfileGet>([](CallContext& ctx) {
            auto& p = *static_cast<Plugin*>(ctx.user);
            return abi::PluginProfile{p.profileEnabled.load(), p.events.load(),       p.eventNanos.load(),
                                      p.maxEventNanos.load(),  p.hostCalls.load(),    p.hostNanos.load(),
                                      p.requestBytes.load(),   p.responseBytes.load()};
        });
        Handle<Op::PluginProfileReset>([](CallContext& ctx) {
            static_cast<Plugin*>(ctx.user)->ResetProfile();
            return Status::Ok;
        });
        Handle<Op::PluginProfileEnable>([](CallContext& ctx, const abi::PluginProfileEnableRequest& req) {
            static_cast<Plugin*>(ctx.user)->profileEnabled.store(req.enabled, std::memory_order_relaxed);
            return Status::Ok;
        });
        Handle<Op::PluginReloadSelf>([this](CallContext& ctx) {
            // Never unload on a guest worker. Calls during Load are rejected to prevent an accidental boot loop.
            if (!static_cast<Plugin*>(ctx.user)->loaded)
                return Status::Unavailable;
            std::lock_guard lock(mutex);
            if (std::ranges::find(reloadNames, ctx.plugin) == reloadNames.end())
                reloadNames.push_back(ctx.plugin);
            lastScan = {};
            return Status::Ok;
        });
    }
}
