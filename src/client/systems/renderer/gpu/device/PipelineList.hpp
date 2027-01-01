#pragma once

#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::gpu {
    // The pipelines of an earlier session by the name of their program, whose number changes between versions.
    // A driver without background compiling builds them while the menu opens, and not when a mob or a particle
    // is first seen.
    struct ListedPipeline {
        std::string program;
        PipelineKey key;
    };
    inline constexpr size_t kMostListedPipelines = 256;

    namespace pipeline_list {
        // Numbers of an older version can mean something else, so the file says what they were made with.
        inline std::string Header() {
            return "perlin-pipelines 1 " + std::to_string(static_cast<int>(conduit::format::count)) + " " +
                   std::to_string(static_cast<int>(VertexLayout::Count));
        }

        inline std::optional<PipelineKey> Unpack(const std::array<uint64_t, 4>& words) {
            const auto bits = [&](size_t word, unsigned shift, unsigned count) {
                return static_cast<uint32_t>((words[word] >> shift) & ((uint64_t{1} << count) - 1));
            };
            PipelineKey key;
            key.program = static_cast<uint16_t>(bits(0, 0, 16));
            key.layout = static_cast<VertexLayout>(bits(0, 16, 8));
            key.cull = static_cast<conduit::cull_mode>(bits(0, 24, 4));
            key.front = static_cast<conduit::front_face>(bits(0, 28, 4));
            key.depthTest = bits(0, 32, 1) != 0;
            key.depthWrite = bits(0, 33, 1) != 0;
            key.blend = bits(0, 34, 1) != 0;
            key.alphaToCoverage = bits(0, 35, 1) != 0;
            key.depthOp = static_cast<conduit::compare_op>(bits(0, 36, 4));
            key.mask = static_cast<conduit::color_mask>(bits(0, 40, 8));
            key.color = static_cast<conduit::format>(bits(0, 48, 16));
            key.srcColor = static_cast<conduit::blend_factor>(bits(1, 0, 8));
            key.dstColor = static_cast<conduit::blend_factor>(bits(1, 8, 8));
            key.srcAlpha = static_cast<conduit::blend_factor>(bits(1, 16, 8));
            key.dstAlpha = static_cast<conduit::blend_factor>(bits(1, 24, 8));
            key.depth = static_cast<conduit::format>(bits(1, 32, 16));
            key.biasConstant = static_cast<int16_t>(bits(1, 48, 16));
            key.biasSlope = static_cast<int16_t>(bits(2, 0, 16));
            key.alphaOp = static_cast<conduit::blend_op>(bits(2, 16, 8));
            key.colorCount = static_cast<uint8_t>(bits(2, 24, 8));
            key.color1 = static_cast<conduit::format>(bits(2, 32, 32));
            key.color2 = static_cast<conduit::format>(bits(3, 0, 32));
            const auto factor = [](conduit::blend_factor f) {
                return f <= conduit::blend_factor::src_alpha_saturate;
            };
            const auto format = [](conduit::format f) {
                return f < conduit::format::count;
            };
            const bool known =
                key.layout < VertexLayout::Count && key.cull <= conduit::cull_mode::front &&
                key.front <= conduit::front_face::clockwise && key.depthOp <= conduit::compare_op::always &&
                key.mask <= conduit::color_mask::all && factor(key.srcColor) && factor(key.dstColor) &&
                factor(key.srcAlpha) && factor(key.dstAlpha) && key.alphaOp <= conduit::blend_op::maximum &&
                key.colorCount <= 3 && format(key.color) && format(key.color1) && format(key.color2) &&
                format(key.depth);
            // Anything the key has no room for means a damaged line.
            if (!known || key.Pack() != words)
                return {};
            return key;
        }

        inline std::string Write(const std::vector<ListedPipeline>& pipelines) {
            std::ostringstream out;
            out << Header() << '\n' << std::hex;
            for (size_t i = 0; i < pipelines.size() && i < kMostListedPipelines; ++i) {
                out << pipelines[i].program;
                for (const uint64_t word : pipelines[i].key.Pack())
                    out << ' ' << word;
                out << '\n';
            }
            return out.str();
        }

        inline std::vector<ListedPipeline> Read(const std::string& text) {
            std::istringstream in(text);
            std::string line;
            std::vector<ListedPipeline> pipelines;
            if (!std::getline(in, line) || line != Header())
                return pipelines;
            while (pipelines.size() < kMostListedPipelines && std::getline(in, line)) {
                std::istringstream fields(line);
                ListedPipeline entry;
                std::array<uint64_t, 4> words{};
                fields >> entry.program >> std::hex;
                for (uint64_t& word : words)
                    fields >> word;
                if (!fields || !(fields >> std::ws).eof())
                    continue;
                if (const auto key = Unpack(words)) {
                    entry.key = *key;
                    pipelines.push_back(std::move(entry));
                }
            }
            return pipelines;
        }
    }
}
