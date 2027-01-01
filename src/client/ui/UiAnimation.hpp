#pragma once

#include "client/ui/HudData.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>

namespace perlin::ui {
    using AnimationCache = std::unordered_map<std::string, json::Value>;

    inline std::string AnimationName(const std::string& ref, const std::string& ns) {
        const std::string name = ref.starts_with('@') ? ref.substr(1) : ref;
        return name.contains('.') ? name : ns + "." + name;
    }

    // The slide and fade that Bedrock gives every screen. Animations that a pack made have other names.
    inline bool IsStockTransition(std::string_view name) {
        constexpr std::string_view space = "common.", container = "container_";
        if (!name.starts_with(space))
            return false;
        name.remove_prefix(space.size());
        if (name.starts_with(container))
            name.remove_prefix(container.size());
        return name.starts_with("screen_entrance_") || name.starts_with("screen_exit_");
    }

    inline json::Value ResolveAnimation(jsonui::engine::UiLibrary& library, AnimationCache& cache,
                                        const std::string& ref, const std::string& ns) {
        const std::string full = AnimationName(ref, ns);
        if (auto cached = cache.find(full); cached != cache.end())
            return cached->second;
        BuildReport report;
        json::Value props = json::Value::MakeObject();
        if (auto node = BuildTree(library, full, EngineRootVariables(), report))
            props = node->props;
        cache.emplace(full, props);
        return props;
    }

    // When the next evaluation can differ while the data stays the same.
    inline double NextMotion(const AnimHost& host, uint64_t eventsBefore) {
        if (host.nextEventSerial != eventsBefore || host.destroyedAdded || host.replayNeeded)
            return host.now;
        double due = std::numeric_limits<double>::infinity();
        for (const auto& [key, track] : host.recs) {
            if (track.finished || track.seen != host.epoch)
                continue;
            if (!track.started) {
                // It waits for an event, unless it was put off to the next evaluation.
                if (track.activation >= host.now)
                    return host.now;
                continue;
            }
            if (!track.sheets.empty() || track.stepFrom != track.stepTo)
                return host.now;
            due = std::min(due, track.stepStart + track.stepDuration);
        }
        return std::isfinite(due) ? due : host.now;
    }

    // The size animation of a screen's entrance ends at the whole parent. A model of a pack with a size
    // of its own keeps that size, as in Bedrock.
    inline void KeepModelSizes(jsonui::engine::UiLibrary& library, AnimationCache& cache, Node& node) {
        const auto* renderer = node.type == "custom" ? node.props.Find("renderer") : nullptr;
        const auto name = renderer ? renderer->StringOrEmpty() : std::string();
        const bool model =
            name == "live_player_renderer" || name == "live_horse_renderer" || name == "paper_doll_renderer";
        if (model && node.props.Find("size")) {
            const auto resizes = [&](const json::Value& track) {
                if (!track.IsString() || !track.StringOrEmpty().starts_with('@'))
                    return false;
                const auto definition = ResolveAnimation(library, cache, track.StringOrEmpty(), node.ns);
                const auto text = [&](const char* key) {
                    const auto* value = definition.Find(key);
                    return value ? value->StringOrEmpty() : std::string();
                };
                return text("anim_type") == "size" && text("play_event").starts_with("screen.");
            };
            if (const auto* tracks = node.props.Find("anims"); tracks && tracks->IsArray()) {
                auto kept = json::Value::MakeArray();
                for (const auto& track : tracks->ArrayOrEmpty())
                    if (!resizes(track))
                        kept.Push(track);
                node.props.Set("anims", std::move(kept));
            }
        }
        for (auto& child : node.children)
            KeepModelSizes(library, cache, *child);
        if (node.gridTemplate)
            KeepModelSizes(library, cache, *node.gridTemplate);
        for (auto& factory : node.factoryControls) {
            if (factory.second)
                KeepModelSizes(library, cache, *factory.second);
            if (factory.deferred && factory.deferred->compiled)
                KeepModelSizes(library, cache, *factory.deferred->compiled);
        }
    }

    // Pages that a menu holds but does not show are built when they show for the first time.
    inline void MarkHiddenPages(Node& node) {
        MarkHiddenBranches(node);
        const auto templates = [](const auto& self, Node& at) -> void {
            for (auto& factory : at.factoryControls) {
                if (factory.second)
                    MarkHiddenPages(*factory.second);
                if (factory.deferred && factory.deferred->compiled)
                    MarkHiddenPages(*factory.deferred->compiled);
            }
            for (auto& child : at.children)
                self(self, *child);
            if (at.gridTemplate)
                self(self, *at.gridTemplate);
        };
        templates(templates, node);
    }

    // For every compiled screen or template of a menu, before it is shown.
    inline void PrepareMenu(jsonui::engine::UiLibrary& library, AnimationCache& cache, Node& node) {
        KeepModelSizes(library, cache, node);
        MarkHiddenPages(node);
    }

    struct ContainerAnimations {
        using Clock = std::chrono::steady_clock;
        AnimHost host;
        AnimationCache definitions;
        // Screens fade by themselves, so the stock transitions of Bedrock are left out.
        bool screenFades = false;

        void Bind(UiServices& services, jsonui::engine::UiLibrary& library) {
            services.anim = &host;
            services.animDef = [this, &library](const std::string& ref, const std::string& ns) {
                if (screenFades && IsStockTransition(AnimationName(ref, ns)))
                    return json::Value::MakeObject();
                return ResolveAnimation(library, definitions, ref, ns);
            };
        }

        bool Active() const {
            // The engine also marks screen.entrance_push as activity on a static tree.
            return host.animating && !host.recs.empty();
        }

        bool NeedsFrame(Clock::time_point now = Clock::now()) const {
            return Active() && now - last >= std::chrono::duration<double>(1.0 / 60.0);
        }

        // Opens the screen again on a layout that is kept.
        void Restart(Clock::time_point now = Clock::now()) {
            Sample(now);
            host.Reopen();
        }

        void Sample(Clock::time_point now = Clock::now()) {
            last = now;
            host.now = std::chrono::duration<double>(now.time_since_epoch()).count();
        }

    private:
        Clock::time_point last{};
    };
}
