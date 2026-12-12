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

namespace perlin::jshader::transform {
    static bool DeclaresGlobal(std::string_view line, std::string_view name) {
        const auto blank = [](char c) {
            return c == ' ' || c == '\t';
        };
        size_t i = 0;
        while (i < line.size() && blank(line[i]))
            i++;
        const auto token = [&](size_t from) {
            size_t end = from;
            while (end < line.size() && !blank(line[end]))
                end++;
            return line.substr(from, end - from);
        };
        const auto isType = [](std::string_view t) {
            if (t == "float" || t == "int" || t == "uint" || t == "bool")
                return true;
            if (t.size() == 5 && (t[0] == 'i' || t[0] == 'u' || t[0] == 'b') && t.substr(1, 3) == "vec")
                return t[4] >= '2' && t[4] <= '4';
            if (t.size() == 4 && (t.starts_with("vec") || t.starts_with("mat")))
                return t[3] >= '2' && t[3] <= '4';
            return false;
        };
        std::string_view type = token(i);
        if (type == "const" && i + 5 < line.size() && blank(line[i + 5])) {
            size_t j = i + 5;
            while (j < line.size() && blank(line[j]))
                j++;
            if (isType(token(j))) {
                i = j;
                type = token(j);
            }
        }
        if (!isType(type))
            return false;
        i += type.size();
        if (i >= line.size() || !blank(line[i]))
            return false;
        while (i < line.size() && blank(line[i]))
            i++;
        if (line.substr(i, name.size()) != name)
            return false;
        i += name.size();
        while (i < line.size() && blank(line[i]))
            i++;
        return i < line.size() && (line[i] == '=' || line[i] == ';');
    }

    static bool RedeclaredAsGlobal(const std::string& glsl, const std::string& name) {
        if (name.empty() || glsl.find(name) == std::string::npos)
            return false;
        int depth = 0;
        size_t pos = 0;
        const std::string_view text(glsl);
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos)
                end = text.size();
            const std::string_view line = text.substr(pos, end - pos);
            if (depth == 0 && DeclaresGlobal(line, name))
                return true;
            for (char c : line) {
                if (c == '{')
                    depth++;
                else if (c == '}' && depth > 0)
                    depth--;
            }
            pos = end + 1;
        }
        return false;
    }

    static std::string AssignBufferSets(const std::string& glsl) {
        static const std::regex re(
            R"(layout\s*\(([^)]*)\)((?:\s+(?:readonly|writeonly|coherent|volatile|restrict))*)\s+buffer\b)");
        const auto mayMatch = [&] {
            const auto word = [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
            };
            for (size_t at = glsl.find("buffer"); at != std::string::npos; at = glsl.find("buffer", at + 1))
                if (at > 0 && std::isspace(static_cast<unsigned char>(glsl[at - 1])) &&
                    (at + 6 >= glsl.size() || !word(glsl[at + 6])))
                    return true;
            return false;
        };
        if (!mayMatch())
            return glsl;
        std::string out;
        size_t last = 0;
        for (auto it = std::sregex_iterator(glsl.begin(), glsl.end(), re); it != std::sregex_iterator();
             ++it) {
            const std::smatch& m = *it;
            std::string layout = m[1].str();
            if (!layout.contains("set"))
                layout = "set = 3, " + layout;
            out += glsl.substr(last, static_cast<size_t>(m.position(0)) - last);
            out += "layout(" + layout + ")" + m[2].str() + " buffer";
            last = static_cast<size_t>(m.position(0) + m.length(0));
        }
        out += glsl.substr(last);
        return out;
    }

    std::string SharedPrelude(StageResult& r, const TransformOptions& options,
                              const std::map<std::string, int>& samplerBindings) {
        std::string glsl = StripFlags(r.glsl);
        std::string block;
        if (!r.uniforms.empty()) {
            std::string globals;
            int reg = 0;
            block = "layout(std140, set = 0, binding = 0) uniform IrisGlobals {\n";
            for (UniformDecl& u : r.uniforms) {
                const std::string member = "iris_u_" + u.name;
                const int count = std::max(1, u.arrayCount);
                const bool matrix = u.type.starts_with("mat");
                int comps = 1;
                if (u.type.size() > 3 && (u.type.starts_with("vec")))
                    comps = u.type[3] - '0';
                else if (u.type.size() > 4 && (u.type.starts_with("ivec") || u.type.starts_with("uvec") ||
                                               u.type.starts_with("bvec")))
                    comps = u.type[4] - '0';
                u.reg = reg;
                u.regsPerElement = matrix ? 4 : 1;
                u.regs = u.regsPerElement * count;
                u.components = matrix ? (u.type == "mat2" ? 4 : u.type == "mat3" ? 9 : 16) : comps;
                reg += u.regs;
                block += std::string("    ") + (matrix ? "mat4 " : "vec4 ") + member;
                if (count > 1 || u.arrayCount > 0)
                    block += "[" + std::to_string(count) + "]";
                block += ";\n";
                auto unpack = [&](const std::string& ref) -> std::string {
                    const std::string& t = u.type;
                    if (t == "float")
                        return ref + ".x";
                    if (t == "int")
                        return "int(" + ref + ".x)";
                    if (t == "uint")
                        return "uint(" + ref + ".x)";
                    if (t == "bool")
                        return "(" + ref + ".x != 0.0)";
                    if (t == "vec2")
                        return ref + ".xy";
                    if (t == "vec3")
                        return ref + ".xyz";
                    if (t == "vec4" || t == "mat4")
                        return ref;
                    if (t == "mat3" || t == "mat2")
                        return t + "(" + ref + ")";
                    if (t == "ivec2" || t == "ivec3" || t == "ivec4" || t == "uvec2" || t == "uvec3" ||
                        t == "uvec4")
                        return t + "(" + ref +
                               (t.back() == '2'   ? ".xy"
                                : t.back() == '3' ? ".xyz"
                                                  : "") +
                               ")";
                    if (t == "bvec2" || t == "bvec3" || t == "bvec4")
                        return "notEqual(" + ref +
                               (t.back() == '2'   ? ".xy"
                                : t.back() == '3' ? ".xyz"
                                                  : "") +
                               ", vec" + t.back() + "(0.0))";
                    return ref;
                };
                if (u.arrayCount > 0) {
                    globals += u.type + " " + u.name + "[" + std::to_string(count) + "] = " + u.type + "[" +
                               std::to_string(count) + "](";
                    for (int i = 0; i < count; i++) {
                        if (i)
                            globals += ", ";
                        globals += unpack(member + "[" + std::to_string(i) + "]");
                    }
                    globals += ");\n";
                } else if (!RedeclaredAsGlobal(glsl, u.name)) {
                    globals += u.type + " " + u.name + " = " + unpack(member) + ";\n";
                }
            }
            block += "};\n" + globals;
        }
        glsl = str::ReplaceFirst(glsl, "/*IRIS_UNIFORM_BLOCK*/", "");
        for (SamplerDecl& smp : r.samplers)
            smp.binding = samplerBindings.at(smp.name);
        std::string samplerText;
        for (const SamplerDecl& s : r.samplers) {
            if (options.splitSamplers && !s.image) {

                std::string texture = s.type;
                const bool shadow =
                    texture.size() > 6 && texture.compare(texture.size() - 6, 6, "Shadow") == 0;
                if (shadow)
                    texture.erase(texture.size() - 6);
                const size_t at = texture.find("sampler");
                if (at == std::string::npos) {
                    r.ok = false;
                    r.error = "unsupported sampler type '" + s.type + "'";
                    continue;
                }
                texture.replace(at, 7, "texture");
                samplerText += "layout(set = 1, binding = " + std::to_string(s.binding * 2) + ") uniform " +
                               texture + " " + s.name + "_iris_t;\n";
                samplerText += "layout(set = 1, binding = " + std::to_string(s.binding * 2 + 1) +
                               ") uniform " + (shadow ? "samplerShadow " : "sampler ") + s.name +
                               "_iris_s;\n";
                samplerText +=
                    "#define " + s.name + " " + s.type + "(" + s.name + "_iris_t, " + s.name + "_iris_s)\n";
                continue;
            }
            if (s.image) {

                const auto slot = options.imageSlots.find(s.name);
                if (slot == options.imageSlots.end()) {
                    r.ok = false;
                    r.error = "image '" + s.name + "' is not declared by the pack (image." + s.name + ")";
                    continue;
                }
                samplerText += "layout(set = 2, binding = " + std::to_string(slot->second);
                std::string format = s.imageFormat;
                if (format.empty())
                    if (const auto f = options.imageFormats.find(s.name); f != options.imageFormats.end())
                        format = f->second;
                if (!format.empty())
                    samplerText += ", " + format;
                samplerText += ") uniform " + s.qualifiers + s.type + " " + s.name + ";\n";
                continue;
            }
            samplerText += "layout(set = 0, binding = " + std::to_string(s.binding);
            samplerText += ") uniform " + s.type + " " + s.name + ";\n";
        }
        glsl = str::ReplaceAll(glsl, "/*SAMPLERS*/", "");
        glsl = AssignBufferSets(glsl);

        if (options.splitSamplers) {
            bool any = false;
            for (const SamplerDecl& smp : r.samplers) {
                if (smp.image || (!smp.type.starts_with("usampler") && !smp.type.starts_with("isampler")))
                    continue;
                const std::string dim = smp.type.substr(8);
                if (dim != "1D" && dim != "2D" && dim != "3D")
                    continue;
                const std::string t = smp.name + "_iris_t, " + smp.name + "_iris_s, ";
                if (!glsl.contains(smp.name))
                    continue;
                const std::regex call("\\b(texture|textureLod)\\s*\\(\\s*" + smp.name + "\\s*,");
                std::string replaced;
                size_t last = 0;
                for (auto it = std::sregex_iterator(glsl.begin(), glsl.end(), call);
                     it != std::sregex_iterator(); ++it) {
                    const std::smatch& m = *it;
                    replaced += glsl.substr(last, static_cast<size_t>(m.position(0)) - last);
                    replaced += (m[1].str() == "texture" ? "iris_inearest_" : "iris_inearestlod_") + dim +
                                "(" + smp.type + ", " + t;
                    last = static_cast<size_t>(m.position(0) + m.length(0));
                    any = true;
                }
                replaced += glsl.substr(last);
                glsl = std::move(replaced);
            }
            if (any)
                samplerText +=
                    R"(#define iris_inearest_1D(T, t, s, c) texelFetch(T(t, s), clamp(int(floor((c) * float(textureSize(T(t, s), 0)))), 0, textureSize(T(t, s), 0) - 1), 0)
#define iris_inearest_2D(T, t, s, c) texelFetch(T(t, s), clamp(ivec2(floor((c) * vec2(textureSize(T(t, s), 0)))), ivec2(0), textureSize(T(t, s), 0) - 1), 0)
#define iris_inearest_3D(T, t, s, c) texelFetch(T(t, s), clamp(ivec3(floor((c) * vec3(textureSize(T(t, s), 0)))), ivec3(0), textureSize(T(t, s), 0) - 1), 0)
#define iris_inearestlod_1D(T, t, s, c, l) texelFetch(T(t, s), clamp(int(floor((c) * float(textureSize(T(t, s), int(l))))), 0, textureSize(T(t, s), int(l)) - 1), int(l))
#define iris_inearestlod_2D(T, t, s, c, l) texelFetch(T(t, s), clamp(ivec2(floor((c) * vec2(textureSize(T(t, s), int(l))))), ivec2(0), textureSize(T(t, s), int(l)) - 1), int(l))
#define iris_inearestlod_3D(T, t, s, c, l) texelFetch(T(t, s), clamp(ivec3(floor((c) * vec3(textureSize(T(t, s), int(l))))), ivec3(0), textureSize(T(t, s), int(l)) - 1), int(l))
)";
        }
        return block + samplerText + "\x01" + glsl;
    }

    std::string RepackBlockComponents(const std::string& text) {
        if (!text.contains("component"))
            return text;
        static const std::regex kBlock(R"(\b(in|out)(\s+)(\w+)\s*\{)");
        static const std::regex kMemberLayout(R"(layout\s*\(([^)]*)\)\s*)");
        static const std::regex kLocation(R"(location\s*=\s*(\d+))");
        std::string out;
        size_t pos = 0;
        for (auto it = std::sregex_iterator(text.begin(), text.end(), kBlock); it != std::sregex_iterator();
             ++it) {
            const size_t start = static_cast<size_t>(it->position(0));
            if (start < pos)
                continue;
            const size_t open = start + static_cast<size_t>(it->length(0)) - 1;
            const size_t close = text.find('}', open);
            if (close == std::string::npos)
                break;
            const std::string body = text.substr(open + 1, close - open - 1);
            if (!body.contains("component"))
                continue;
            int lowest = -1;
            std::string cleaned;
            size_t at = 0;
            for (auto m = std::sregex_iterator(body.begin(), body.end(), kMemberLayout);
                 m != std::sregex_iterator(); ++m) {
                const std::string args = (*m)[1].str();
                std::smatch loc;
                if (!std::regex_search(args, loc, kLocation))
                    continue;
                const int l = std::atoi(loc[1].str().c_str());
                lowest = lowest < 0 ? l : std::min(lowest, l);
                cleaned += body.substr(at, static_cast<size_t>(m->position(0)) - at);
                at = static_cast<size_t>(m->position(0) + m->length(0));
            }
            cleaned += body.substr(at);
            if (lowest < 0)
                continue;
            size_t lineStart = text.rfind('\n', start);
            lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
            const std::string before = text.substr(lineStart, start - lineStart);
            out += text.substr(pos, start - pos);
            if (!before.contains("layout"))
                out += "layout(location = " + std::to_string(lowest) + ") ";
            out += text.substr(start, open + 1 - start) + cleaned + "}";
            pos = close + 1;
        }
        if (pos == 0)
            return text;
        out += text.substr(pos);
        return out;
    }

}
