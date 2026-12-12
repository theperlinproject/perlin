#include "TintTranslator.hpp"
#include "WgslResources.hpp"
#include "src/tint/api/tint.h"
#include "src/tint/lang/wgsl/reader/reader.h"
#include "src/tint/utils/diagnostic/source.h"
#include <spirv_cross.hpp>
#include <mutex>
#include <regex>
#include <string_view>
#include <unordered_set>

namespace perlin::jshader {
    namespace {
        bool IsDepthName(std::string_view name) {
            if (!name.ends_with("_iris_t"))
                return false;
            name.remove_suffix(7);
            return name == "depthtex0" || name == "depthtex1" || name == "depthtex2" || name == "gdepthtex" ||
                   name == "shadowtex0" || name == "shadowtex1" || name == "shadowtex0HW" ||
                   name == "shadowtex1HW" || name == "watershadow" || name == "shadow";
        }
    }
    bool TranslateWithTint(const std::vector<uint32_t>& words, std::string& wgsl, std::string& error) {
        wgsl.clear();
        error.clear();
        constexpr size_t maxBytes = 32u * 1024u * 1024u;
        if (words.size() < 5 || words.size() > maxBytes / 4 || words[0] != 0x07230203u) {
            error = "invalid SPIR-V binary or size";
            return false;
        }
        try {
            // Inspect SPIR-V before translation, while Java sampler names are
            // still available. Tint may sanitize the final WGSL identifiers.
            spirv_cross::Compiler reflection(words);
            const auto resources = reflection.get_shader_resources();
            if (!resources.storage_buffers.empty() || !resources.storage_images.empty() ||
                !resources.push_constant_buffers.empty()) {
                error = "WebGPU Java pack storage resources are not supported yet";
                return false;
            }
            std::unordered_set<uint32_t> depthSlots;
            for (const auto* list : {&resources.uniform_buffers, &resources.separate_samplers,
                                     &resources.separate_images, &resources.sampled_images}) {
                for (const auto& r : *list) {
                    const auto group = reflection.get_decoration(r.id, spv::DecorationDescriptorSet);
                    const auto binding = reflection.get_decoration(r.id, spv::DecorationBinding);
                    if (group > 1) {
                        error = "unsupported WebGPU shader resource group";
                        return false;
                    }
                    if (list == &resources.separate_images || list == &resources.sampled_images) {
                        const auto& image = reflection.get_type(r.base_type_id);
                        if (reflection.get_type(image.image.type).basetype != spirv_cross::SPIRType::Float) {
                            error = "WebGPU Java pack integer textures are not supported yet";
                            return false;
                        }
                        if (group == 1 && (binding % 2) == 0 &&
                            (IsDepthName(r.name) || IsDepthName(reflection.get_name(r.id))))
                            depthSlots.insert(binding);
                    }
                }
            }
            static std::once_flag init;
            std::call_once(init, [] {
                tint::Initialize();
            });
            tint::wgsl::writer::ProgramOptions options;
            options.allow_non_uniform_derivatives = true;
            auto converted = tint::SpirvToWgsl(words, options);
            if (converted != tint::Success) {
                error = "Tint SPIR-V: " + converted.Failure().reason;
                return false;
            }
            auto source = std::move(converted.Get());
            if (source.size() > maxBytes) {
                error = "WGSL exceeds translator limits";
                return false;
            }
            if (!AdaptWgslResources(source, depthSlots, error))
                return false;
            // Conduit uses the same derivative diagnostic for transformed Java packs.
            // Revalidate after changing the depth resource types and operations.
            // Conduit prepends this module diagnostic itself; avoid duplicates.
            static const std::regex derivative(
                R"(diagnostic\s*\(\s*off\s*,\s*derivative_uniformity\s*\)\s*;)");
            source = std::regex_replace(source, derivative, "");
            std::string validationSource = "diagnostic(off, derivative_uniformity);\n" + source;
            tint::Source::File file("perlin-java.wgsl", validationSource);
            const auto program = tint::wgsl::reader::Parse(&file);
            if (!program.IsValid()) {
                error = "Tint WGSL: " + program.Diagnostics().Str();
                return false;
            }
            wgsl = std::move(source);
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }
}
