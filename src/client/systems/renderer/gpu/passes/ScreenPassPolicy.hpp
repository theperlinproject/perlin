#pragma once

#include "client/systems/renderer/gpu/passes/Programs.hpp"
#include "util/Platform.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <conduit/types.hpp>
#include <span>

namespace perlin::gpu {
    constexpr bool AndroidScreenPasses(platform::Os os, conduit::api api, conduit::format screen,
                                       bool software, bool safeMode) {
        return os == platform::Os::Android && api == conduit::api::gles &&
               screen == conduit::format::rgba8_unorm && !software && !safeMode;
    }

    constexpr bool DrawsOverlayAfterPost(conduit::api api) {
        return api == conduit::api::d3d12 || api == conduit::api::vulkan;
    }

    // Tiled GPUs save a store and a load of the whole screen when the hand and the HUD join the final pass.
    constexpr bool PostOverlay(conduit::api api, conduit::format screen, bool software, bool safeMode) {
        return DrawsOverlayAfterPost(api) && !software && !safeMode &&
               (screen == conduit::format::bgra8_unorm || screen == conduit::format::rgba8_unorm);
    }

    constexpr bool PostOutputView(View view) {
        return view == View::BlurOut || view == View::Up0 || view == View::Up1;
    }

    // The full-screen draw overwrites color but must leave the hand's clear depth untouched.
    template <class Stage> constexpr bool ScreenPostOutput(const Stage& stage) {
        return stage.kind == Stage::Kind::Pass && stage.toScreen && stage.overwrite && !stage.clearColor &&
               !stage.reuseDepth && stage.views.size() == 1 && PostOutputView(stage.views.front());
    }

    // Terrain preparation can precede the screen pass. An occlusion continuation
    // must keep both attachment loads and stay on its side of the compute work.
    template <class Stage> constexpr bool DirectScreenWorld(const Stage& stage, bool afterOcclusion) {
        if (stage.kind != Stage::Kind::Pass || !stage.toScreen || !stage.useScreenDepth || stage.overwrite ||
            stage.reuseDepth || stage.views.empty())
            return false;
        if (stage.views.front() == View::World)
            return stage.clearColor && stage.clearDepth;
        return afterOcclusion && stage.views.front() == View::WorldLate && !stage.clearColor &&
               !stage.clearDepth;
    }

    constexpr bool OverlayTailView(View view) {
        return view == View::HudDoll || view == View::Debug || view == View::Doll || view == View::Top ||
               view == View::ExportUi || view == View::GuiOver || view == View::TopOver;
    }

    // A final flat overlay can inherit the HUD depth attachment. Only its discarded
    // depth clear disappears. The hand, mod hooks and capture stay at their original boundary.
    template <class Stage, class UsesDepth>
    constexpr bool FlatOverlayTail(const Stage& base, const Stage& tail, UsesDepth usesDepth) {
        const auto overlay = [](const Stage& pass) {
            return pass.kind == Stage::Kind::Pass && pass.toScreen && pass.useScreenDepth &&
                   pass.clearDepth && !pass.clearColor && !pass.reuseDepth && !pass.overwrite &&
                   pass.discardDepth && !pass.views.empty();
        };
        return overlay(base) && overlay(tail) &&
               (base.views.front() == View::Hand || base.views.front() == View::HudDoll) &&
               tail.views.front() == View::Doll && std::ranges::all_of(tail.views, OverlayTailView) &&
               std::ranges::none_of(tail.views, usesDepth);
    }

    // SplitOverlayStages can omit either doll pass. Never search past a copy
    // or another HUD hook. Only Metal can reset depth inside the shared pass.
    inline constexpr std::array kScreenOverlays{View::Hand, View::HudDoll, View::Doll};

    template <class Stage>
    constexpr size_t ScreenOverlayCount(std::span<const Stage> passes, conduit::api api) {
        if (api != conduit::api::metal && api != conduit::api::gles && !DrawsOverlayAfterPost(api))
            return 0;
        size_t count = 0;
        for (View first : kScreenOverlays) {
            if (count == passes.size())
                break;
            const auto& pass = passes[count];
            if (pass.kind != Stage::Kind::Pass || !pass.toScreen || !pass.useScreenDepth || pass.clearColor ||
                !pass.clearDepth || pass.overwrite || pass.reuseDepth || pass.views.empty() ||
                (api == conduit::api::metal && !pass.discardDepth) ||
                (count && !std::ranges::all_of(pass.views, OverlayTailView)))
                break;
            if (first == View::HudDoll && pass.views.front() == View::Doll)
                continue;
            if (pass.views.front() != first)
                break;
            ++count;
            if (api != conduit::api::metal)
                break;
        }
        return count;
    }

    // Only discarded depth can be reset locally. Include every draw in a
    // depth-using view, as cached instances can reuse its first draw's state.
    template <class Stage, class Rect, class DrawsFor>
    constexpr Rect OverlayDepthReset(const Stage& stage, Rect full, DrawsFor drawsFor) {
        if (!stage.discardDepth)
            return full;
        uint32_t left = full.width, top = full.height, right = 0, bottom = 0;
        for (View view : stage.views) {
            const auto& draws = drawsFor(view);
            if (std::ranges::none_of(draws, [](const auto& draw) {
                    return draw.usesDepth;
                }))
                continue;
            for (const auto& draw : draws) {
                const auto& r = draw.rect;
                if (!draw.scissor || r.x < 0 || r.y < 0 || !r.width || !r.height ||
                    static_cast<uint64_t>(r.x) + r.width > full.width ||
                    static_cast<uint64_t>(r.y) + r.height > full.height)
                    return full;
                const auto x = static_cast<uint32_t>(r.x), y = static_cast<uint32_t>(r.y);
                left = std::min(left, x);
                top = std::min(top, y);
                right = std::max(right, x + r.width);
                bottom = std::max(bottom, y + r.height);
            }
        }
        if (!right)
            return {0, 0, 0, 0};
        return {static_cast<int32_t>(left), static_cast<int32_t>(top), right - left, bottom - top};
    }

    // A depth-tested overlay needs its own clear after a direct world draw. A depthless
    // overlay may skip that clear only if no later pass loads its result.
    constexpr bool CanShareGlesDepth(bool postOutput, bool overlayUsesDepth, bool discardOverlayDepth) {
        return postOutput || (!overlayUsesDepth && discardOverlayDepth);
    }
}
