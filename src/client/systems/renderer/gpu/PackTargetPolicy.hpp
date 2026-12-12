#pragma once
#include <conduit/device.hpp>

namespace perlin::gpu {
    struct PackTargetChoice {
        bool valid = false;
        bool fallback = false;
        bool linear = false;
    };

    inline constexpr PackTargetChoice ChoosePackTarget(conduit::format_use requested,
                                                       conduit::format_use halfFloat, bool linear,
                                                       bool checkFilter) {
        using conduit::format_use;
        const auto usable = [](format_use f) {
            return conduit::has(f, format_use::sampled) && conduit::has(f, format_use::color_target) &&
                   conduit::has(f, format_use::blendable);
        };
        const auto filterable = [](format_use f) {
            return conduit::has(f, format_use::sampled_linear);
        };
        // Preserve requested precision when usable. Float textures that lack
        // linear filtering can make a WebGL sampler incomplete even for texelFetch.
        if (usable(requested) && (!checkFilter || !linear || filterable(requested)))
            return {true, false, linear};
        if (usable(halfFloat) && (!checkFilter || !linear || filterable(halfFloat)))
            return {true, true, linear};
        if (usable(requested))
            return {true, false, false};
        if (usable(halfFloat))
            return {true, true, false};
        return {};
    }
}
