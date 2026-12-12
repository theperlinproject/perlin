#include "client/systems/javashaders/TransformInternal.hpp"
#include "client/systems/javashaders/SamplerRename.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <cstring>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace perlin::jshader {
    using namespace transform;
    const std::vector<UniformDecl>& BuiltinUniformDecls() {
        static const std::vector<UniformDecl> decls = {
            {"iris_ModelViewMat", "mat4", "", 0},   {"iris_ModelViewMatInverse", "mat4", "", 0},
            {"iris_ProjMat", "mat4", "", 0},        {"iris_ProjMatInverse", "mat4", "", 0},
            {"iris_NormalMat", "mat3", "", 0},      {"iris_TextureMat", "mat4", "2", 2},
            {"iris_FogColor", "vec4", "", 0},       {"iris_FogDensity", "float", "", 0},
            {"iris_FogStart", "float", "", 0},      {"iris_FogEnd", "float", "", 0},
            {"iris_FogScale", "float", "", 0},      {"iris_ViewHeight", "float", "", 0},
            {"iris_ColorModulator", "vec4", "", 0},
        };
        return decls;
    }

    ProgramResult TransformProgram(const ExpandedSource& vertexSource, const ExpandedSource& fragmentSource,
                                   const TransformOptions& options) {
        ProgramResult program;
        static const char* kDefaultVertex =
            "#version 120\nvarying vec4 color;\nvarying vec2 texcoord;\nvoid main(){ gl_Position = "
            "ftransform(); texcoord = gl_MultiTexCoord0.st; color = gl_Color; }\n";
        static const char* kDefaultFragment =
            "#version 120\nuniform sampler2D iris_texture_default;\nvarying vec4 color;\nvarying vec2 "
            "texcoord;\nvoid main(){ gl_FragData[0] = texture2D(iris_texture_default, texcoord) * color; }\n";
        std::string vs = vertexSource.text.empty() ? kDefaultVertex : vertexSource.text;
        {
            static const std::regex instanceUniform(
                R"(uniform\s+(?:highp\s+|mediump\s+|lowp\s+)?int\s+instanceId\s*;)");
            if (vs.contains("instanceId"))
                vs = std::regex_replace(vs, instanceUniform, "#define instanceId gl_InstanceID\n");
        }
        const std::string fs = fragmentSource.text.empty() ? kDefaultFragment : fragmentSource.text;
        program.vertex = TransformStage(Stage::Vertex, vs, options);
        program.fragment = TransformStage(Stage::Fragment, fs, options);
        if (!program.ok())
            return program;

        const bool dynamicLights = options.dynamicLights && program.vertex.vertexInputs.uv2 &&
                                   (options.availableAttribs & AttribBit(kAttribPosition)) &&
                                   (options.availableAttribs & AttribBit(kAttribTexCoord5));
        if (dynamicLights) {
            program.vertex.vertexInputs.position = true;
            auto& uniforms = program.vertex.uniforms;
            auto add = [&](UniformDecl d) {
                if (std::none_of(uniforms.begin(), uniforms.end(), [&](const auto& u) {
                        return u.name == d.name;
                    }))
                    uniforms.push_back(std::move(d));
            };
            add({"iris_ModelViewMat", "mat4", "", 0});
            add({"gbufferModelViewInverse", "mat4", "", 0});
            add({"perlinDynamicLights", "vec4", "8", 8});
            add({"perlinDynamicCount", "float", "", 0});
        }
        {
            std::vector<UniformDecl> merged = program.vertex.uniforms;
            for (const UniformDecl& u : program.fragment.uniforms) {
                bool found = false;
                for (const UniformDecl& m : merged)
                    if (m.name == u.name) {
                        found = true;
                        if (m.type != u.type || m.arrayCount != u.arrayCount) {
                            program.fragment.ok = false;
                            program.fragment.error =
                                "uniform '" + u.name + "' is declared with different types in the two stages";
                        }
                    }
                if (!found)
                    merged.push_back(u);
            }
            program.uniforms = std::move(merged);
            program.vertex.uniforms = program.uniforms;
            program.fragment.uniforms = program.uniforms;
            if (!program.ok())
                return program;
        }

        std::map<std::string, int> samplerBindings;
        {
            std::set<int> used;
            for (const StageResult* st : {&program.vertex, &program.fragment})
                for (const SamplerDecl& smp : st->samplers) {
                    const auto fixed = options.fixedSamplerSlots.find(smp.name);
                    if (fixed != options.fixedSamplerSlots.end()) {
                        samplerBindings[smp.name] = fixed->second;
                        used.insert(fixed->second);
                    }
                }
            int cursor = 0;
            for (const StageResult* st : {&program.vertex, &program.fragment})
                for (const SamplerDecl& smp : st->samplers) {
                    if (samplerBindings.contains(smp.name))
                        continue;
                    while (used.contains(cursor))
                        cursor++;
                    samplerBindings[smp.name] = cursor;
                    used.insert(cursor);
                }
        }

        struct Link {
            std::string type, interp;
            int arrayCount = 0;
            int location = -1;
            bool inVertexOut = false, inFragmentIn = false;
        };
        std::map<std::string, Link> links;
        bool fogCoord =
            HasFlag(program.vertex.glsl, "FOGCOORD") || HasFlag(program.fragment.glsl, "FOGCOORD");
        for (const InterfaceVar& v : program.vertex.outputs) {
            Link& l = links[v.name];
            l.type = v.type;
            l.interp = v.interpolation;
            l.arrayCount = v.arrayCount;
            l.inVertexOut = true;
            if (v.location >= 0)
                l.location = v.location;
        }
        for (const InterfaceVar& v : program.fragment.inputs) {
            Link& l = links[v.name];
            if (l.type.empty()) {
                l.type = v.type;
                l.arrayCount = v.arrayCount;
            }
            if (l.interp.empty())
                l.interp = v.interpolation;
            l.inFragmentIn = true;
            if (v.location >= 0 && l.location < 0)
                l.location = v.location;
        }
        const bool frontColor = HasFlag(program.fragment.glsl, "FRONTCOLOR");
        if (frontColor) {
            Link& l = links["iris_FrontColorIn"];
            l.type = "vec4";
            l.inVertexOut = l.inFragmentIn = true;
        }
        if (fogCoord) {
            Link& l = links["iris_FogFragCoord"];
            l.type = "float";
            l.inVertexOut = l.inFragmentIn = true;
        }
        const std::string allGlsl = program.vertex.glsl + "\n" + program.fragment.glsl;
        const auto piecesOf = [&](const Link& l) {
            if (l.arrayCount > 0 || IsPlainVaryingType(l.type))
                return std::vector<VaryingPiece>{};
            return FlattenVarying(allGlsl, l.type);
        };
        const auto slotsOf = [&](const Link& l) {
            if (const auto pieces = piecesOf(l); !pieces.empty())
                return static_cast<int>(pieces.size());
            int per = TypeSlots(l.type);
            if (per == 1)
                if (const int members = StructSlots(allGlsl, l.type); members > 0)
                    per = members;
            return per * std::max(1, l.arrayCount);
        };
        std::set<int> taken;
        for (const auto& kv : links)
            if (kv.second.location >= 0) {
                const int slots = slotsOf(kv.second);
                for (int s = 0; s < slots; s++)
                    taken.insert(kv.second.location + s);
            }
        int next = 0;
        for (auto& kv : links) {
            Link& l = kv.second;
            if (l.location >= 0)
                continue;
            const int slots = slotsOf(l);
            for (;;) {
                bool free = true;
                for (int s = 0; s < slots; s++)
                    if (taken.contains(next + s)) {
                        free = false;
                        break;
                    }
                if (free)
                    break;
                next++;
            }
            l.location = next;
            for (int s = 0; s < slots; s++)
                taken.insert(next + s);
            next += slots;
        }

        auto varyingDecl = [&](const std::string& name, const Link& l, bool out, std::string* copy = nullptr,
                               bool zero = false) {
            if (const auto pieces = piecesOf(l); !pieces.empty()) {
                std::string s = l.type + " " + name + ";\n";
                for (size_t i = 0; i < pieces.size(); i++) {
                    const std::string piece = name + "__" + pieces[i].suffix;
                    s += "layout(location = " + std::to_string(l.location + static_cast<int>(i)) + ") ";
                    if (!l.interp.empty())
                        s += l.interp + " ";
                    s += std::string(out ? "out " : "in ") + pieces[i].type + " " + piece + ";\n";
                    if (copy) {
                        const bool real = pieces[i].type == "float" || pieces[i].type.starts_with("vec");
                        const std::string zeroValue =
                            real ? pieces[i].type + "(0.0)" : pieces[i].type + "(0)";
                        if (out)
                            *copy +=
                                "    " + piece + " = " + (zero ? zeroValue : name + pieces[i].access) + ";\n";
                        else
                            *copy += "    " + name + pieces[i].access + " = " + piece + ";\n";
                    }
                }
                return s;
            }
            if (l.arrayCount > 0 && l.type.starts_with("mat") && l.type.size() >= 4) {
                const int cols = l.type[3] - '0';
                const int rows = l.type.size() == 6 && l.type[4] == 'x' ? l.type[5] - '0' : cols;
                const std::string colType = "vec" + std::to_string(rows);
                std::string s = l.type + " " + name + "[" + std::to_string(l.arrayCount) + "];\n";
                for (int i = 0; i < l.arrayCount; i++)
                    for (int j = 0; j < cols; j++) {
                        const std::string piece = name + "__m" + std::to_string(i) + "_" + std::to_string(j);
                        const std::string access = "[" + std::to_string(i) + "][" + std::to_string(j) + "]";
                        s += "layout(location = " + std::to_string(l.location + i * cols + j) + ") ";
                        if (!l.interp.empty())
                            s += l.interp + " ";
                        s += std::string(out ? "out " : "in ") + colType + " " + piece + ";\n";
                        if (copy) {
                            if (out)
                                *copy += "    " + piece + " = " + (zero ? colType + "(0.0)" : name + access) +
                                         ";\n";
                            else
                                *copy += "    " + name + access + " = " + piece + ";\n";
                        }
                    }
                return s;
            }
            std::string s = "layout(location = " + std::to_string(l.location) + ") ";
            if (!l.interp.empty())
                s += l.interp + " ";
            s += out ? "out " : "in ";
            s += l.type + " " + name;
            if (l.arrayCount > 0)
                s += "[" + std::to_string(l.arrayCount) + "]";
            return s + ";\n";
        };

        const auto sharedPrelude = [&](StageResult& r, bool) {
            return SharedPrelude(r, options, samplerBindings);
        };

        {
            StageResult& r = program.vertex;
            std::string head = "#version 450\n";
            std::string text = sharedPrelude(r, true);
            const size_t sep = text.find('\x01');
            std::string samplerText = text.substr(0, sep), body = text.substr(sep + 1);
            std::string attrs;
            const VertexInputs& vi = r.vertexInputs;
            auto have = [&](int loc) {
                return (options.availableAttribs >> loc) & 1u;
            };
            auto emitAttr = [&](int loc, const std::string& type, const std::string& name,
                                const std::string& fallback) {
                if (have(loc))
                    attrs += "layout(location = " + std::to_string(loc) + ") in " + type + " " + name + ";\n";
                else
                    attrs += type + " " + name + " = " + fallback + ";\n";
            };
            if (vi.position)
                emitAttr(kAttribPosition, "vec3", "iris_Position", "vec3(0.0)");
            if (vi.color)
                emitAttr(kAttribColor0, "vec4", "iris_Color", "vec4(1.0)");
            if (vi.uv0)
                emitAttr(kAttribTexCoord0, "vec2", "iris_UV0", "vec2(0.0)");
            if (vi.uv1)
                emitAttr(kAttribTexCoord1, "vec2", "iris_UV1", "vec2(0.0)");
            if (vi.normal)
                emitAttr(kAttribNormal, "vec3", "iris_Normal", "vec3(0.0, 1.0, 0.0)");
            if (vi.uv2) {
                emitAttr(kAttribTexCoord5, "vec2", dynamicLights ? "iris_UV2Raw" : "iris_UV2", "vec2(240.0)");
                if (dynamicLights)
                    attrs += "vec2 iris_UV2;\n";
            }
            int userAttrib = 0;
            for (const InterfaceVar& v : r.inputs) {
                int loc;
                if (v.name == "mc_Entity")
                    loc = kAttribTexCoord2;
                else if (v.name == "mc_midTexCoord")
                    loc = kAttribTexCoord3;
                else if (v.name == "at_tangent")
                    loc = kAttribTangent;
                else if (v.name == "at_midBlock")
                    loc = kAttribTexCoord4;
                else
                    loc = kAttribTexCoord6 + userAttrib++;
                if (loc > kAttribTexCoord15) {
                    r.ok = false;
                    r.error = "too many vertex attributes";
                }
                std::string fallback = v.type + "(0.0)";
                if (v.name == "mc_Entity")
                    fallback = v.type == "float" ? "-1.0" : v.type + "(-1.0)";
                else if (v.name == "at_tangent")
                    fallback = v.type == "vec4" ? "vec4(1.0, 0.0, 0.0, 1.0)" : fallback;
                if (!v.type.starts_with("vec") && v.type != "float")
                    fallback = v.type + "(0)";
                emitAttr(loc, v.type, v.name, fallback);
            }
            body = str::ReplaceAll(body, "/*ATTR*/", "");
            std::string varyings, flatCopy;
            for (const InterfaceVar& v : r.outputs) {
                const Link& l = links[v.name];
                varyings += varyingDecl(v.name, l, true, &flatCopy);
            }
            if (fogCoord)
                varyings += varyingDecl("iris_FogFragCoord", links["iris_FogFragCoord"], true);
            if (frontColor)
                varyings += varyingDecl("iris_FrontColorIn", links["iris_FrontColorIn"], true);

            std::string zeroFill;
            for (const auto& [linkName, l] : links) {
                if (!l.inFragmentIn || l.inVertexOut)
                    continue;
                varyings += varyingDecl(linkName, l, true, &flatCopy, true);
                if (!piecesOf(l).empty())
                    continue;
                const std::string zero =
                    l.type.starts_with("mat") || l.type.starts_with("vec") || l.type == "float"
                        ? l.type + "(0.0)"
                        : l.type + "(0)";
                if (l.arrayCount > 0)
                    zeroFill += "    for (int i = 0; i < " + std::to_string(l.arrayCount) + "; i++) " +
                                linkName + "[i] = " + zero + ";\n";
                else
                    zeroFill += "    " + linkName + " = " + zero + ";\n";
            }
            body = str::ReplaceAll(body, "/*VARYING_OUT*/", "");
            std::string prelude;
            prelude += "#define PERLIN_VULKAN_GLSL 1\n";
            if (HasFlag(r.glsl, "SHADOW2D"))
                prelude += "#define iris_shadow2D(s, c) vec4(textureLod(s, c, 0.0))\n";
            if (HasFlag(r.glsl, "SHADOW2DLOD"))
                prelude += "#define iris_shadow2DLod(s, c, l) vec4(textureLod(s, c, l))\n";
            if (HasFlag(r.glsl, "SHADOW2DPROJ"))
                prelude += "#define iris_shadow2DProj(s, c) vec4(textureProj(s, c))\n";

            if (body.contains("iris_FrontColorSink"))
                prelude += "vec4 iris_FrontColorSink;\n";
            if (body.contains("mc_chunkFade") && !attrs.contains("mc_chunkFade"))
                prelude += "const float mc_chunkFade = 1.0;\n";
            std::string lightInit;
            if (dynamicLights)
                lightInit = R"glsl(
    iris_UV2 = iris_UV2Raw;
    if (perlinDynamicCount > 0.0) {
        vec3 relative = (gbufferModelViewInverse * iris_ModelViewMat * vec4(iris_Position, 1.0)).xyz;
        float level = iris_UV2Raw.x / 16.0;
        for (int i = 0; i < clamp(int(perlinDynamicCount), 0, 8); ++i) {
            vec4 light = perlinDynamicLights[i];
            level = max(level, light.w - length(relative - light.xyz));
        }
        iris_UV2.x = clamp(level * 16.0, 0.0, 240.0);
    }
)glsl";
            std::string footer =
                "\nvoid main() {\n" + zeroFill + lightInit + "    iris_user_main();\n" + flatCopy;
            if (frontColor)
                footer += std::string("    iris_FrontColorIn = ") +
                          (body.contains("iris_FrontColorSink") ? "iris_FrontColorSink" : "vec4(1.0)") +
                          ";\n";
            if (options.flipVertexY)
                footer += "    gl_Position.y = -gl_Position.y;\n";
            if (options.zeroToOneDepth)
                footer += "    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n";
            footer += "}\n";
            const std::string structs = HoistStructs(body);
            r.glsl = head + structs + attrs + varyings + samplerText + prelude + body + footer;
        }
        {
            StageResult& r = program.fragment;
            const std::string flagsSource = r.glsl;
            std::string head = "#version 450\n";
            std::string text = sharedPrelude(r, false);
            const size_t sep = text.find('\x01');
            std::string samplerText = text.substr(0, sep), body = text.substr(sep + 1);
            std::string varyings, flatLoad;
            for (const InterfaceVar& v : r.inputs) {
                const Link& l = links[v.name];
                varyings += varyingDecl(v.name, l, false, &flatLoad);
            }
            if (fogCoord)
                varyings += varyingDecl("iris_FogFragCoord", links["iris_FogFragCoord"], false);
            if (frontColor)
                varyings += varyingDecl("iris_FrontColorIn", links["iris_FrontColorIn"], false);
            body = str::ReplaceAll(body, "/*VARYING_IN*/", "");
            std::string outs;
            std::set<int> usedLoc;
            for (const InterfaceVar& v : r.outputs)
                if (v.location >= 0)
                    usedLoc.insert(v.location);
            int loc = 0;
            std::vector<std::pair<int, InterfaceVar>> placed;
            for (const InterfaceVar& v : r.outputs) {
                int l = v.location;
                if (l < 0) {
                    while (usedLoc.contains(loc))
                        loc++;
                    l = loc;
                    usedLoc.insert(l);
                }
                placed.emplace_back(l, v);
            }
            const int fragData = FlagNumber(flagsSource, "FRAGDATA");
            for (int i = 0; i < fragData; i++) {
                if (usedLoc.contains(i) && !HasFlag(flagsSource, "NEVER")) {
                    bool user = false;
                    for (auto& p : placed)
                        if (p.first == i)
                            user = true;
                    if (user)
                        continue;
                }
                outs += "layout(location = " + std::to_string(i) + ") out vec4 iris_FragData" +
                        std::to_string(i) + ";\n";
                usedLoc.insert(i);
            }
            for (auto& p : placed) {
                outs += "layout(location = " + std::to_string(p.first) + ") out " + p.second.type + " " +
                        p.second.name;
                if (p.second.arrayCount > 0)
                    outs += "[" + std::to_string(p.second.arrayCount) + "]";
                outs += ";\n";
                r.drawBuffers.push_back(p.first);
                if (!UsesWord(body, p.second.name))
                    r.silentOutputs.push_back(p.first);
            }
            for (int i = 0; i < fragData; i++) {
                r.drawBuffers.push_back(i);
                if (!usedLoc.contains(i) || std::ranges::any_of(placed, [&](const auto& p) {
                        return p.first == i;
                    }))
                    continue;
                if (!UsesWord(body, "iris_FragData" + std::to_string(i)) && !body.contains("iris_FragData["))
                    r.silentOutputs.push_back(i);
            }
            std::ranges::sort(r.drawBuffers);
            r.drawBuffers.erase(std::unique(r.drawBuffers.begin(), r.drawBuffers.end()), r.drawBuffers.end());
            body = str::ReplaceAll(body, "/*FRAGOUT*/", "");

            std::string prelude;
            if (HasFlag(flagsSource, "SHADOW2D"))
                prelude += options.explicitLod ? "#define iris_shadow2D(s, c) vec4(textureLod(s, c, 0.0))\n"
                                               : "#define iris_shadow2D(s, c) vec4(texture(s, c))\n";
            if (HasFlag(flagsSource, "SHADOW2DLOD"))
                prelude += "#define iris_shadow2DLod(s, c, l) vec4(textureLod(s, c, l))\n";
            if (HasFlag(flagsSource, "SHADOW2DPROJ"))
                prelude += "#define iris_shadow2DProj(s, c) vec4(textureProj(s, c))\n";
            std::string fragCoord;
            std::string mainPrefix;
            if (options.flipFragCoordY && HasFlag(flagsSource, "FRAGCOORD")) {
                fragCoord = "vec4 iris_FragCoord;\n";
                mainPrefix = "    iris_FragCoord = vec4(gl_FragCoord.x, iris_ViewHeight - gl_FragCoord.y, "
                             "gl_FragCoord.z, gl_FragCoord.w);\n";
            }

            std::string alphaTest;
            if (!options.alphaTest.empty() && outs.contains(" out vec4 iris_FragData0;"))
                alphaTest = "    if (!(iris_FragData0.a " + options.alphaTest + ")) discard;\n";
            std::string footer =
                "\nvoid main() {\n" + mainPrefix + flatLoad + "    iris_user_main();\n" + alphaTest + "}\n";
            const std::string structs = HoistStructs(body);
            r.glsl = head + structs + varyings + outs + samplerText + prelude + fragCoord + body + footer;
            if (!mainPrefix.empty() && !r.glsl.contains("IrisGlobals")) {
                r.ok = false;
                r.error = "internal: iris_ViewHeight requested without uniform block";
            }
        }
        program.vertex.glsl = RepackBlockComponents(program.vertex.glsl);
        program.fragment.glsl = RepackBlockComponents(program.fragment.glsl);
        program.uniforms = program.vertex.uniforms;
        program.uniformRegs = 0;
        for (const UniformDecl& u : program.uniforms)
            program.uniformRegs += u.regs;
        return program;
    }

    namespace {
        std::string ClampSubscripts(const std::string& text, const std::map<std::string, int>& arrays,
                                    size_t skipFrom, size_t skipTo, int depth) {
            if (depth > 8)
                return text;
            const auto word = [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
            };
            std::string out;
            size_t i = 0;
            while (i < text.size()) {
                if (!word(text[i]) || (i > 0 && word(text[i - 1]))) {
                    out += text[i++];
                    continue;
                }
                size_t e = i;
                while (e < text.size() && word(text[e]))
                    e++;
                const std::string name = text.substr(i, e - i);
                const auto it = arrays.find(name);
                out += name;
                if (it == arrays.end() || (i >= skipFrom && i < skipTo) || (i > 0 && text[i - 1] == '.')) {
                    i = e;
                    continue;
                }
                size_t at = e;
                for (int dim = 0; dim < it->second; dim++) {
                    size_t open = at;
                    while (open < text.size() && std::isspace(static_cast<unsigned char>(text[open])))
                        open++;
                    if (open >= text.size() || text[open] != '[')
                        break;
                    int level = 0;
                    size_t close = open;
                    for (; close < text.size(); close++) {
                        if (text[close] == '[')
                            level++;
                        else if (text[close] == ']' && --level == 0)
                            break;
                    }
                    if (close >= text.size())
                        break;
                    const std::string inner =
                        ClampSubscripts(text.substr(open + 1, close - open - 1), arrays, std::string::npos,
                                        std::string::npos, depth + 1);
                    std::string len = name;
                    for (int k = 0; k < dim; k++)
                        len += "[0]";
                    out += text.substr(at, open - at) + "[clamp(int(" + inner + "), 0, " + len +
                           ".length() - 1)]";
                    at = close + 1;
                }
                i = at;
            }
            return out;
        }

        std::string ClampSharedIndices(const std::string& body) {
            if (!body.contains("shared"))
                return body;
            static const std::regex decl(
                R"(\bshared\s+(?:(?:highp|mediump|lowp|precise)\s+)*\w+\s+(\w+)\s*((?:\[[^\]\[;]*\]\s*)+);)");
            std::map<std::string, int> arrays;
            std::vector<std::pair<size_t, size_t>> decls;
            for (auto it = std::sregex_iterator(body.begin(), body.end(), decl); it != std::sregex_iterator();
                 ++it) {
                const std::string dims = (*it)[2].str();
                arrays[(*it)[1].str()] = static_cast<int>(std::ranges::count(dims, '['));
                decls.emplace_back(static_cast<size_t>(it->position(0)),
                                   static_cast<size_t>(it->position(0) + it->length(0)));
            }
            if (arrays.empty())
                return body;
            std::string out;
            size_t last = 0;
            for (const auto& [from, to] : decls) {
                out += ClampSubscripts(body.substr(last, from - last), arrays, std::string::npos,
                                       std::string::npos, 0);
                out += body.substr(from, to - from);
                last = to;
            }
            out += ClampSubscripts(body.substr(last), arrays, std::string::npos, std::string::npos, 0);
            return out;
        }
    }

    ComputeResult TransformCompute(const ExpandedSource& source, const TransformOptions& options) {
        ComputeResult out;
        out.stage = TransformStage(Stage::Compute, source.text, options);
        StageResult& r = out.stage;
        if (!r.ok)
            return out;

        const std::string& text = r.glsl;
        std::smatch m;
        static const std::regex local(R"(local_size_([xyz])\s*=\s*([0-9]+))");
        for (auto it = std::sregex_iterator(text.begin(), text.end(), local); it != std::sregex_iterator();
             ++it) {
            const int axis = (*it)[1].str()[0] - 'x';
            out.localSize[axis] = static_cast<uint32_t>(std::max(1, std::atoi((*it)[2].str().c_str())));
        }
        static const std::regex groups(
            R"(const\s+ivec3\s+workGroups\s*=\s*ivec3\s*\(\s*([0-9]+)\s*,\s*([0-9]+)\s*,\s*([0-9]+)\s*\))");
        static const std::regex render(
            R"(const\s+vec2\s+workGroupsRender\s*=\s*vec2\s*\(\s*([0-9.eE+-]+)\s*,\s*([0-9.eE+-]+)\s*\))");
        if (std::regex_search(text, m, groups)) {
            out.fixedGroups = true;
            for (int a = 0; a < 3; a++)
                out.workGroups[a] = static_cast<uint32_t>(std::atoi(m[a + 1].str().c_str()));
        } else if (std::regex_search(text, m, render)) {
            out.workGroupsRender[0] = static_cast<float>(std::atof(m[1].str().c_str()));
            out.workGroupsRender[1] = static_cast<float>(std::atof(m[2].str().c_str()));
        }
        std::map<std::string, int> bindings;
        {
            std::set<int> used;
            for (const SamplerDecl& smp : r.samplers)
                if (const auto fixed = options.fixedSamplerSlots.find(smp.name);
                    fixed != options.fixedSamplerSlots.end()) {
                    bindings[smp.name] = fixed->second;
                    used.insert(fixed->second);
                }
            int cursor = 0;
            for (const SamplerDecl& smp : r.samplers) {
                if (bindings.contains(smp.name))
                    continue;
                while (used.contains(cursor))
                    cursor++;
                bindings[smp.name] = cursor;
                used.insert(cursor);
            }
        }
        const std::string prelude = SharedPrelude(r, options, bindings);
        for (const UniformDecl& u : r.uniforms)
            out.uniformRegs = std::max(out.uniformRegs, u.reg + u.regs);
        const size_t sep = prelude.find('\x01');
        std::string samplerText = prelude.substr(0, sep), body = ClampSharedIndices(prelude.substr(sep + 1));
        const std::string structs = HoistStructs(body);
        std::string shadowPrelude;
        if (HasFlag(text, "SHADOW2D"))
            shadowPrelude += "#define iris_shadow2D(s, c) vec4(textureLod(s, c, 0.0))\n";
        if (HasFlag(text, "SHADOW2DLOD"))
            shadowPrelude += "#define iris_shadow2DLod(s, c, l) vec4(textureLod(s, c, l))\n";
        if (HasFlag(text, "SHADOW2DPROJ"))
            shadowPrelude += "#define iris_shadow2DProj(s, c) vec4(textureProj(s, c))\n";
        r.glsl = "#version 450\n#define PERLIN_VULKAN_GLSL 1\n" + structs + samplerText + shadowPrelude +
                 body + "\nvoid main() {\n    iris_user_main();\n}\n";
        return out;
    }
}
