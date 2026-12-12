#pragma once

#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/javashaders/Include.hpp"
#include <algorithm>

namespace perlin::gpu::pack_detail {
    inline conduit::blend_factor GlFactor(int gl) {
        using F = conduit::blend_factor;
        switch (gl) {
        case 0:
            return F::zero;
        case 1:
            return F::one;
        case 0x300:
            return F::src_color;
        case 0x301:
            return F::inv_src_color;
        case 0x302:
            return F::src_alpha;
        case 0x303:
            return F::inv_src_alpha;
        case 0x304:
            return F::dst_alpha;
        case 0x305:
            return F::inv_dst_alpha;
        case 0x306:
            return F::dst_color;
        case 0x307:
            return F::inv_dst_color;
        case 0x308:
            return F::src_alpha_saturate;
        }
        return F::one;
    }

    inline jshader::ExpandedSource MakeSource(const char* text) {
        jshader::ExpandedSource s;
        s.text = text;
        const size_t lines = static_cast<size_t>(std::ranges::count(s.text, '\n')) + 1;
        s.origins.assign(lines, jshader::LineOrigin{"builtin", 0});
        s.files.insert("builtin");
        return s;
    }

    inline constexpr const char* kFullscreenVertex =
        "#version 120\nvarying vec2 texcoord;\nvoid main() { gl_Position = "
        "ftransform(); texcoord = gl_MultiTexCoord0.xy; }\n";

    inline constexpr const char* kReverseDepthFragment =
        "#version 120\nuniform sampler2D depthtex0;\nvarying vec2 texcoord;\nvoid main() { gl_FragDepth "
        "= 1.0 - texture2D(depthtex0, texcoord).r; }\n";
    inline constexpr const char* kEmptyFragment = "#version 120\nvoid main() {}\n";
    inline constexpr const char* kCopyColorFragment =
        "#version 120\nuniform sampler2D colortex0;\nvarying vec2 texcoord;\n/* DRAWBUFFERS:0 */\nvoid "
        "main() { gl_FragData[0] = texture2D(colortex0, texcoord); }\n";

}
