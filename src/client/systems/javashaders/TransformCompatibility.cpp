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
    std::string BuildPrefix(const TransformOptions& options) {
        std::string out = "#version 450\n";
        for (const auto& m : options.macros)
            out += "#define " + m.first + " " + m.second + "\n";
        return out;
    }

    static bool UnsupportedExtension(std::string_view name) {
        static constexpr std::string_view kPrefixes[] = {"GL_EXT_shader_explicit_arithmetic_types",
                                                         "GL_EXT_shader_16bit_storage",
                                                         "GL_EXT_shader_8bit_storage",
                                                         "GL_EXT_shader_atomic_float",
                                                         "GL_NV_",
                                                         "GL_AMD_",
                                                         "GL_INTEL_",
                                                         "GL_ARB_gpu_shader_int64"};
        for (const std::string_view prefix : kPrefixes)
            if (name.starts_with(prefix))
                return true;
        return false;
    }

    static std::string HideUnsupportedExtensions(const std::string& line) {
        std::string out;
        out.reserve(line.size() + 32);
        for (size_t i = 0; i < line.size();) {
            if (line.compare(i, 3, "GL_") == 0 &&
                (i == 0 || !(std::isalnum(static_cast<unsigned char>(line[i - 1])) || line[i - 1] == '_'))) {
                size_t e = i;
                while (e < line.size() &&
                       (std::isalnum(static_cast<unsigned char>(line[e])) || line[e] == '_'))
                    e++;
                const std::string_view word(line.data() + i, e - i);
                if (UnsupportedExtension(word))
                    out += "PERLIN_NO_";
                out += word;
                i = e;
                continue;
            }
            out += line[i++];
        }
        return out;
    }

    bool ExtractVersion(const std::string& src, int& version, bool& compat, std::string& body) {
        std::istringstream in(src);
        std::string line;
        body.clear();
        version = 110;
        compat = false;
        while (std::getline(in, line)) {
            size_t a = line.find_first_not_of(" \t");
            if (a != std::string::npos && line[a] == '#') {
                size_t b = line.find_first_not_of(" \t", a + 1);
                if (b != std::string::npos && line.compare(b, 7, "version") == 0) {
                    std::istringstream vs(line.substr(b + 7));
                    std::string v, profile;
                    vs >> v >> profile;
                    version = std::atoi(v.c_str());
                    compat = profile == "compatibility";
                    body += "\n";
                    continue;
                }
                if (b != std::string::npos && line.compare(b, 9, "extension") == 0) {
                    body += "\n";
                    continue;
                }
                if (b != std::string::npos &&
                    (line.compare(b, 2, "if") == 0 || line.compare(b, 4, "elif") == 0) &&
                    line.find("GL_") != std::string::npos)
                    line = HideUnsupportedExtensions(line);
            }
            body += line;
            body += '\n';
        }
        return true;
    }

    static int ArrayCountOf(const std::string& expr) {
        int n = 0;
        if (ParseIntLiteral(expr, n))
            return n;
        return -1;
    }

    int EvalSize(const std::string& expr, const std::map<std::string, int>& consts) {
        std::string e = StripSpace(expr);
        int n = 0;
        if (ParseIntLiteral(e, n))
            return n;
        const auto it = consts.find(e);
        if (it != consts.end())
            return it->second;
        for (char op : {'*', '+', '-', '/'}) {
            const size_t at = e.find(op);
            if (at != std::string::npos && at > 0) {
                const int a = EvalSize(e.substr(0, at), consts), b = EvalSize(e.substr(at + 1), consts);
                if (a < 0 || b < 0)
                    return -1;
                return op == '*' ? a * b : op == '+' ? a + b : op == '-' ? a - b : (b ? a / b : -1);
            }
        }
        return -1;
    }

    std::string AllowRedefinition(const std::string& text) {
        std::string out;
        out.reserve(text.size() + 4096);
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos)
                end = text.size();
            const std::string line = text.substr(pos, end - pos);
            size_t a = line.find_first_not_of(" \t");
            if (a != std::string::npos && line[a] == '#') {
                size_t b = line.find_first_not_of(" \t", a + 1);
                if (b != std::string::npos && line.compare(b, 6, "define") == 0) {
                    size_t c = line.find_first_not_of(" \t", b + 6);
                    if (c != std::string::npos) {
                        size_t d = c;
                        while (d < line.size() &&
                               (std::isalnum(static_cast<unsigned char>(line[d])) || line[d] == '_'))
                            d++;
                        if (d > c)
                            out += "#undef " + line.substr(c, d - c) + "\n";
                    }
                }
            }
            out += line;
            out += '\n';
            pos = end + 1;
        }
        return out;
    }

    std::string DropRepeatedGlobalConsts(const std::string& text) {
        if (!text.contains("const"))
            return text;
        std::set<std::string> seen;
        std::string out;
        out.reserve(text.size());
        int depth = 0;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos)
                end = text.size();
            const std::string_view line(text.data() + pos, end - pos);
            pos = end + 1;
            bool drop = false;
            if (depth == 0) {
                size_t i = line.find_first_not_of(" \t");
                if (i != std::string_view::npos && line.substr(i, 6) == "const " &&
                    line.find('{') == std::string_view::npos && line.find('(') == std::string_view::npos &&
                    !line.empty() && line.find_last_not_of(" \t\r") != std::string_view::npos &&
                    line[line.find_last_not_of(" \t\r")] == ';' && line.find(',') == std::string_view::npos) {
                    const size_t eq = line.find('=');
                    if (eq != std::string_view::npos) {
                        size_t e = line.find_last_not_of(" \t", eq - 1);
                        size_t n = e;
                        while (n > 0 &&
                               (std::isalnum(static_cast<unsigned char>(line[n - 1])) || line[n - 1] == '_'))
                            n--;
                        if (e != std::string_view::npos && n <= e) {
                            const std::string name(line.substr(n, e - n + 1));
                            drop = !seen.insert(name).second;
                        }
                    }
                }
            }
            for (char c : line) {
                if (c == '{')
                    depth++;
                else if (c == '}' && depth > 0)
                    depth--;
            }
            if (!drop)
                out += line;
            out += '\n';
        }
        return out;
    }

    static bool KnownEngineSampler(std::string_view n) {
        const auto numbered = [&](std::string_view prefix, int count) {
            if (!n.starts_with(prefix) || n.size() == prefix.size())
                return false;
            const std::string_view rest = n.substr(prefix.size());
            if (rest.size() > 2 || !std::all_of(rest.begin(), rest.end(), [](char c) {
                    return std::isdigit(static_cast<unsigned char>(c));
                }))
                return false;
            return std::atoi(std::string(rest).c_str()) < count;
        };
        return numbered("colortex", 16) || numbered("depthtex", 3) || numbered("shadowtex", 2) ||
               numbered("shadowcolor", 2) || numbered("gaux", 5) || n == "noisetex" || n == "gcolor" ||
               n == "gdepth" || n == "gnormal" || n == "gdepthtex" || n == "composite" || n == "gtexture";
    }

    static bool IsDeclaredIn(const std::string& text, const std::string& name) {
        static const std::set<std::string, std::less<>> kDeclarers = {
            "uniform",   "float",           "int",          "uint",       "bool",       "vec2",   "vec3",
            "vec4",      "ivec2",           "ivec3",        "ivec4",      "uvec2",      "uvec3",  "uvec4",
            "bvec2",     "bvec3",           "bvec4",        "mat2",       "mat3",       "mat4",   "double",
            "sampler2D", "sampler2DShadow", "sampler3D",    "usampler2D", "isampler2D", "define", "in",
            "out",       "varying",         "attribute",    "highp",      "mediump",    "lowp",   "const",
            "flat",      "smooth",          "noperspective"};
        const auto word = [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        };
        for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1)) {
            if ((at > 0 && word(text[at - 1])) ||
                (at + name.size() < text.size() && word(text[at + name.size()])))
                continue;
            size_t e = at;
            while (e > 0 && (text[e - 1] == ' ' || text[e - 1] == '\t'))
                e--;
            size_t b = e;
            while (b > 0 && word(text[b - 1]))
                b--;
            if (b < e && kDeclarers.contains(std::string_view(text.data() + b, e - b)))
                return true;
        }
        return false;
    }

    bool UsesWord(const std::string& text, const std::string& name) {
        const auto word = [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        };
        for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
            if (!(at > 0 && word(text[at - 1])) &&
                !(at + name.size() < text.size() && word(text[at + name.size()])))
                return true;
        return false;
    }

    std::string DeclareMissingBuiltins(const std::string& text) {
        static const char* const kCalls[] = {"texture",          "textureLod",      "texelFetch",
                                             "texture2D",        "texture2DLod",    "textureSize",
                                             "textureGather",    "textureGrad",     "textureOffset",
                                             "texelFetchOffset", "textureLodOffset"};
        static const std::pair<const char*, const char*> kUniforms[] = {{"frameTimeCounter", "float"},
                                                                        {"frameTime", "float"},
                                                                        {"rainStrength", "float"},
                                                                        {"wetness", "float"},
                                                                        {"thunderStrength", "float"},
                                                                        {"sunAngle", "float"},
                                                                        {"shadowAngle", "float"},
                                                                        {"near", "float"},
                                                                        {"far", "float"},
                                                                        {"aspectRatio", "float"},
                                                                        {"viewWidth", "float"},
                                                                        {"viewHeight", "float"},
                                                                        {"eyeAltitude", "float"},
                                                                        {"blindness", "float"},
                                                                        {"nightVision", "float"},
                                                                        {"screenBrightness", "float"},
                                                                        {"centerDepthSmooth", "float"},
                                                                        {"darknessFactor", "float"},
                                                                        {"playerMood", "float"},
                                                                        {"worldTime", "int"},
                                                                        {"worldDay", "int"},
                                                                        {"moonPhase", "int"},
                                                                        {"frameCounter", "int"},
                                                                        {"isEyeInWater", "int"},
                                                                        {"heldItemId", "int"},
                                                                        {"heldItemId2", "int"},
                                                                        {"heldBlockLightValue", "int"},
                                                                        {"heldBlockLightValue2", "int"},
                                                                        {"eyeBrightness", "ivec2"},
                                                                        {"eyeBrightnessSmooth", "ivec2"},
                                                                        {"atlasSize", "ivec2"},
                                                                        {"cameraPosition", "vec3"},
                                                                        {"previousCameraPosition", "vec3"},
                                                                        {"sunPosition", "vec3"},
                                                                        {"moonPosition", "vec3"},
                                                                        {"shadowLightPosition", "vec3"},
                                                                        {"upPosition", "vec3"},
                                                                        {"fogColor", "vec3"},
                                                                        {"skyColor", "vec3"},
                                                                        {"gbufferModelView", "mat4"},
                                                                        {"gbufferModelViewInverse", "mat4"},
                                                                        {"gbufferProjection", "mat4"},
                                                                        {"gbufferProjectionInverse", "mat4"},
                                                                        {"gbufferPreviousModelView", "mat4"},
                                                                        {"gbufferPreviousProjection", "mat4"},
                                                                        {"shadowModelView", "mat4"},
                                                                        {"shadowModelViewInverse", "mat4"},
                                                                        {"shadowProjection", "mat4"},
                                                                        {"shadowProjectionInverse", "mat4"},
                                                                        {"entityId", "int"},
                                                                        {"blockEntityId", "int"},
                                                                        {"currentRenderedItemId", "int"},
                                                                        {"renderStage", "int"},
                                                                        {"fogMode", "int"},
                                                                        {"fogStart", "float"},
                                                                        {"fogEnd", "float"},
                                                                        {"fogDensity", "float"},
                                                                        {"entityColor", "vec4"},
                                                                        {"lightningBoltPosition", "vec4"},
                                                                        {"hideGUI", "int"}};
        std::set<std::string> samplers;
        for (const char* call : kCalls) {
            const std::string needle = std::string(call) + "(";
            for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
                if (at > 0 && (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_'))
                    continue;
                size_t i = text.find_first_not_of(" \t\n", at + needle.size());
                size_t e = i;
                while (e < text.size() &&
                       (std::isalnum(static_cast<unsigned char>(text[e])) || text[e] == '_'))
                    e++;
                if (i == std::string::npos || e == i)
                    continue;
                const std::string name = text.substr(i, e - i);
                if (KnownEngineSampler(name))
                    samplers.insert(name);
            }
        }
        std::string declarations;
        for (const std::string& name : samplers)
            if (!IsDeclaredIn(text, name))
                declarations += "uniform sampler2D " + name + ";\n";
        for (const auto& [name, type] : kUniforms)
            if (UsesWord(text, name) && !IsDeclaredIn(text, name))
                declarations += std::string("uniform ") + type + " " + name + ";\n";
        if (declarations.empty())
            return text;
        const size_t first = text.find_first_not_of(" \t\n");
        size_t insertAt = 0;
        if (first != std::string::npos && text.compare(first, 8, "#version") == 0)
            insertAt = text.find('\n', first) + 1;
        return text.substr(0, insertAt) + declarations + text.substr(insertAt);
    }

    static std::string ReplaceWord(const std::string& text, std::string_view from, std::string_view to) {
        std::string out;
        out.reserve(text.size());
        const auto word = [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        };
        size_t pos = 0;
        for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + from.size())) {
            if ((at > 0 && word(text[at - 1])) ||
                (at + from.size() < text.size() && word(text[at + from.size()])))
                continue;
            out.append(text, pos, at - pos);
            out += to;
            pos = at + from.size();
        }
        out.append(text, pos);
        return out;
    }

    std::string ChunkOffsetSemantics(std::string text) {
        if (!UsesWord(text, "chunkOffset"))
            return text;
        text = ReplaceWord(text, "chunkOffset", "iris_ChunkOffset");
        text = ReplaceWord(text, "modelViewMatrixInverse", "iris_ChunkModelViewInverse");
        text = ReplaceWord(text, "modelViewMatrix", "iris_ChunkModelView");
        std::string decls;
        for (const auto& [name, type] : {std::pair<const char*, const char*>{"iris_ChunkOffset", "vec3"},
                                         {"iris_ChunkModelView", "mat4"},
                                         {"iris_ChunkModelViewInverse", "mat4"}})
            if (UsesWord(text, name) && !IsDeclaredIn(text, name))
                decls += std::string("uniform ") + type + " " + name + ";\n";
        if (decls.empty())
            return text;
        size_t at = 0;
        if (text.starts_with("#version")) {
            at = text.find('\n');
            at = at == std::string::npos ? text.size() : at + 1;
        }
        while (true) {
            const size_t lineEnd = text.find('\n', at);
            const std::string line =
                text.substr(at, lineEnd == std::string::npos ? std::string::npos : lineEnd - at);
            const size_t first = line.find_first_not_of(" \t");
            if (first == std::string::npos || !line.substr(first).starts_with("#extension") ||
                lineEnd == std::string::npos)
                break;
            at = lineEnd + 1;
        }
        return text.insert(at, decls);
    }

    std::string PolyfillExtensions(std::string text) {
        std::string defines;
        if (text.contains("max3(") || text.contains("min3(") || text.contains("mid3(")) {
            defines += "#define max3(a, b, c) max(a, max(b, c))\n";
            defines += "#define min3(a, b, c) min(a, min(b, c))\n";
            defines += "#define mid3(a, b, c) max(min(a, b), min(max(a, b), c))\n";
        }
        if (text.contains("subgroup") || text.contains("gl_Subgroup") || text.contains("gl_NumSubgroups")) {
            static const char* const kIdentity[] = {"subgroupBroadcastFirst",
                                                    "subgroupAdd",
                                                    "subgroupMul",
                                                    "subgroupMin",
                                                    "subgroupMax",
                                                    "subgroupAnd",
                                                    "subgroupOr",
                                                    "subgroupXor",
                                                    "subgroupInclusiveAdd",
                                                    "subgroupInclusiveMul",
                                                    "subgroupInclusiveMin",
                                                    "subgroupInclusiveMax",
                                                    "subgroupInclusiveAnd",
                                                    "subgroupInclusiveOr",
                                                    "subgroupInclusiveXor",
                                                    "subgroupAll",
                                                    "subgroupAny",
                                                    "subgroupClusteredAdd",
                                                    "subgroupClusteredMin",
                                                    "subgroupClusteredMax"};
            for (const char* fn : kIdentity)
                if (text.contains(fn))
                    defines += std::string("#define ") + fn + "(x) (x)\n";
            static const char* const kSecondArg[] = {"subgroupBroadcast", "subgroupShuffle",
                                                     "subgroupShuffleXor", "subgroupShuffleUp",
                                                     "subgroupShuffleDown"};
            for (const char* fn : kSecondArg)
                if (text.contains(fn))
                    defines += std::string("#define ") + fn + "(x, y) (x)\n";
            if (text.contains("subgroupExclusiveAdd"))
                defines += "#define subgroupExclusiveAdd(x) ((x) - (x))\n";
            if (text.contains("subgroupAllEqual"))
                defines += "#define subgroupAllEqual(x) true\n";
            if (text.contains("subgroupElect"))
                defines += "#define subgroupElect() true\n";
            if (text.contains("subgroupBallotExclusiveBitCount"))
                defines += "#define subgroupBallotExclusiveBitCount(v) 0u\n";
            if (text.contains("subgroupBallotInclusiveBitCount"))
                defines += "#define subgroupBallotInclusiveBitCount(v) ((v).x & 1u)\n";
            if (text.contains("subgroupBallotFindLSB"))
                defines += "#define subgroupBallotFindLSB(v) 0u\n";
            if (text.contains("subgroupBallotFindMSB"))
                defines += "#define subgroupBallotFindMSB(v) 0u\n";
            if (text.contains("subgroupBallotBitExtract"))
                defines += "#define subgroupBallotBitExtract(v, i) ((((v).x >> (i)) & 1u) != 0u)\n";
            if (text.contains("subgroupInverseBallot"))
                defines += "#define subgroupInverseBallot(v) (((v).x & 1u) != 0u)\n";
            if (text.contains("subgroupBallotBitCount"))
                defines += "#define subgroupBallotBitCount(v) uint(bitCount((v).x))\n";
            if (text.contains("subgroupBallot"))
                defines += "#define subgroupBallot(b) uvec4((b) ? 1u : 0u, 0u, 0u, 0u)\n";
            if (text.contains("subgroupBarrier"))
                defines += "#define subgroupBarrier() memoryBarrierShared()\n";
            if (text.contains("subgroupMemoryBarrier"))
                defines += "#define subgroupMemoryBarrierShared() memoryBarrierShared()\n"
                           "#define subgroupMemoryBarrier() memoryBarrier()\n";
            text = ReplaceWord(text, "gl_SubgroupSize", "1u");
            text = ReplaceWord(text, "gl_SubgroupInvocationID", "0u");
            text = ReplaceWord(text, "gl_SubgroupEqMask", "uvec4(1u, 0u, 0u, 0u)");
            text = ReplaceWord(text, "gl_SubgroupLtMask", "uvec4(0u)");
            text = ReplaceWord(text, "gl_SubgroupLeMask", "uvec4(1u, 0u, 0u, 0u)");
            text = ReplaceWord(text, "gl_SubgroupID", "gl_LocalInvocationIndex");
            text = ReplaceWord(text, "gl_NumSubgroups",
                               "(gl_WorkGroupSize.x * gl_WorkGroupSize.y * gl_WorkGroupSize.z)");
        }
        if (defines.empty())
            return text;
        return defines + text;
    }

    std::string BalanceConditionals(const std::string& text) {
        std::string out;
        out.reserve(text.size());
        int depth = 0;
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos)
                end = text.size();
            const std::string line = text.substr(pos, end - pos);
            pos = end + 1;
            const size_t a = line.find_first_not_of(" \t");
            if (a != std::string::npos && line[a] == '#') {
                const size_t b = line.find_first_not_of(" \t", a + 1);
                const auto is = [&](const char* word) {
                    const size_t n = std::strlen(word);
                    return b != std::string::npos && line.compare(b, n, word) == 0 &&
                           (b + n >= line.size() || !std::isalnum(static_cast<unsigned char>(line[b + n])));
                };
                if (is("if") || is("ifdef") || is("ifndef")) {
                    depth++;
                } else if (is("endif")) {
                    if (depth == 0) {
                        out += '\n';
                        continue;
                    }
                    depth--;
                } else if ((is("else") || is("elif")) && depth == 0) {
                    out += '\n';
                    continue;
                }
            }
            out += line;
            out += '\n';
        }
        while (depth-- > 0)
            out += "#endif\n";
        return out;
    }

    std::string RepairConditionals(const std::string& text) {
        std::set<std::string> empty;
        {
            size_t at = 0;
            while (at < text.size()) {
                size_t end = text.find('\n', at);
                if (end == std::string::npos)
                    end = text.size();
                const std::string_view line(text.data() + at, end - at);
                const size_t h = line.find_first_not_of(" \t");
                if (h != std::string_view::npos && line[h] == '#') {
                    const size_t d = line.find_first_not_of(" \t", h + 1);
                    if (d != std::string_view::npos && line.substr(d, 6) == "define") {
                        size_t n = line.find_first_not_of(" \t", d + 6);
                        size_t e = n;
                        while (e < line.size() &&
                               (std::isalnum(static_cast<unsigned char>(line[e])) || line[e] == '_'))
                            e++;
                        if (n != std::string_view::npos && e > n &&
                            line.find_first_not_of(" \t\r", e) == std::string_view::npos)
                            empty.insert(std::string(line.substr(n, e - n)));
                    }
                }
                at = end + 1;
            }
        }
        const auto fillEmpty = [&](const std::string& expr) {
            std::string result;
            bool afterDefined = false;
            for (size_t i = 0; i < expr.size();) {
                if (std::isalpha(static_cast<unsigned char>(expr[i])) || expr[i] == '_') {
                    size_t e = i;
                    while (e < expr.size() &&
                           (std::isalnum(static_cast<unsigned char>(expr[e])) || expr[e] == '_'))
                        e++;
                    const std::string word = expr.substr(i, e - i);
                    result += !afterDefined && empty.contains(word) ? std::string("1") : word;
                    afterDefined = word == "defined";
                    i = e;
                    continue;
                }
                if (expr[i] != ' ' && expr[i] != '\t' && expr[i] != '(')
                    afterDefined = false;
                result += expr[i++];
            }
            return result;
        };
        std::map<std::string, std::string> numeric;
        const auto numberLiteral = [](std::string_view v) {
            size_t i = 0;
            if (i < v.size() && (v[i] == '-' || v[i] == '+'))
                i++;
            size_t digits = 0;
            while (i < v.size() && std::isdigit(static_cast<unsigned char>(v[i]))) {
                i++;
                digits++;
            }
            if (i < v.size() && v[i] == '.') {
                i++;
                while (i < v.size() && std::isdigit(static_cast<unsigned char>(v[i]))) {
                    i++;
                    digits++;
                }
            }
            if (i < v.size() && (v[i] == 'f' || v[i] == 'F'))
                i++;
            return digits > 0 && i == v.size();
        };
        const auto scaleFloats = [&](const std::string& expr) {
            std::string sub;
            bool afterDefined = false, anyFloat = false;
            for (size_t i = 0; i < expr.size();) {
                if (std::isalpha(static_cast<unsigned char>(expr[i])) || expr[i] == '_') {
                    size_t e = i;
                    while (e < expr.size() &&
                           (std::isalnum(static_cast<unsigned char>(expr[e])) || expr[e] == '_'))
                        e++;
                    const std::string word = expr.substr(i, e - i);
                    const auto it = afterDefined ? numeric.end() : numeric.find(word);
                    sub += it != numeric.end() ? "(" + it->second + ")" : word;
                    afterDefined = word == "defined";
                    i = e;
                    continue;
                }
                if (expr[i] != ' ' && expr[i] != '\t' && expr[i] != '(')
                    afterDefined = false;
                sub += expr[i++];
            }
            std::string scaled;
            for (size_t i = 0; i < sub.size();) {
                const bool startsNumber = std::isdigit(static_cast<unsigned char>(sub[i])) ||
                                          (sub[i] == '.' && i + 1 < sub.size() &&
                                           std::isdigit(static_cast<unsigned char>(sub[i + 1])));
                const bool partOfWord =
                    i > 0 && (std::isalnum(static_cast<unsigned char>(sub[i - 1])) || sub[i - 1] == '_');
                if (!startsNumber || partOfWord ||
                    (sub.compare(i, 2, "0x") == 0 || sub.compare(i, 2, "0X") == 0)) {
                    scaled += sub[i++];
                    continue;
                }
                size_t e = i;
                while (e < sub.size() && (std::isdigit(static_cast<unsigned char>(sub[e])) || sub[e] == '.'))
                    e++;
                const std::string number = sub.substr(i, e - i);
                if (number.contains('.'))
                    anyFloat = true;
                while (e < sub.size() && (sub[e] == 'f' || sub[e] == 'F' || sub[e] == 'u' || sub[e] == 'U'))
                    e++;
                scaled += std::to_string(std::llround(std::strtod(number.c_str(), nullptr) * 1000.0));
                i = e;
            }
            return anyFloat ? scaled : expr;
        };
        std::string out;
        out.reserve(text.size());
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos)
                end = text.size();
            std::string line = text.substr(pos, end - pos);
            size_t a = line.find_first_not_of(" \t");
            if (a != std::string::npos && line[a] == '#') {
                size_t b = line.find_first_not_of(" \t", a + 1);
                if (b != std::string::npos &&
                    (line.compare(b, 6, "define") == 0 || line.compare(b, 5, "undef") == 0)) {
                    const bool define = line.compare(b, 6, "define") == 0;
                    size_t n = line.find_first_not_of(" \t", b + (define ? 6 : 5));
                    size_t e = n;
                    while (e < line.size() &&
                           (std::isalnum(static_cast<unsigned char>(line[e])) || line[e] == '_'))
                        e++;
                    if (n != std::string::npos && e > n) {
                        const std::string name = line.substr(n, e - n);
                        std::string value =
                            define && (e >= line.size() || line[e] != '(') ? line.substr(e) : std::string();
                        if (const size_t c = value.find("//"); c != std::string::npos)
                            value.resize(c);
                        const size_t v0 = value.find_first_not_of(" \t\r");
                        const size_t v1 = value.find_last_not_of(" \t\r");
                        value = v0 == std::string::npos ? std::string() : value.substr(v0, v1 - v0 + 1);
                        if (define && numberLiteral(value))
                            numeric[name] = value;
                        else
                            numeric.erase(name);
                    }
                }
                const bool isIf =
                    b != std::string::npos && line.compare(b, 2, "if") == 0 &&
                    (b + 2 >= line.size() || !std::isalpha(static_cast<unsigned char>(line[b + 2])) ||
                     line.compare(b, 5, "ifdef") == 0 || line.compare(b, 6, "ifndef") == 0);
                const bool isElif = b != std::string::npos && line.compare(b, 4, "elif") == 0;
                if ((isIf && line.compare(b, 5, "ifdef") != 0 && line.compare(b, 6, "ifndef") != 0) ||
                    isElif) {
                    {
                        const size_t kw = b + (isElif ? 4 : 2);
                        std::string expr = line.substr(kw);
                        if (const size_t c = expr.find("//"); c != std::string::npos)
                            expr.resize(c);
                        if (!empty.empty())
                            expr = fillEmpty(expr);
                        line = line.substr(0, kw) + scaleFloats(expr);
                    }
                    int depth = 0;
                    bool bad = false;
                    for (char c : line.substr(b)) {
                        if (c == '(')
                            depth++;
                        else if (c == ')' && --depth < 0)
                            bad = true;
                    }
                    if (depth != 0 || bad)
                        line = line.substr(0, b) + (isElif ? "elif 0" : "if 0");
                }
            }
            out += line;
            out += '\n';
            pos = end + 1;
        }
        return out;
    }

    bool IsIrisVertexAttribute(const std::string& name) {
        return name == "vaPosition" || name == "vaColor" || name == "vaUV0" || name == "vaUV2" ||
               name == "vaNormal";
    }

    std::string RenameGlMacros(const std::string& text) {
        static const std::regex define(R"(#\s*define\s+(GL_[A-Za-z0-9_]*))");
        if (!text.contains("GL_"))
            return text;
        std::set<std::string> names;
        for (auto it = std::sregex_iterator(text.begin(), text.end(), define); it != std::sregex_iterator();
             ++it)
            names.insert((*it)[1].str());
        std::string out = text;
        for (const std::string& name : names) {
            std::string result;
            size_t pos = 0;
            while (true) {
                const size_t at = out.find(name, pos);
                if (at == std::string::npos) {
                    result += out.substr(pos);
                    break;
                }
                const bool before =
                    at > 0 && (std::isalnum(static_cast<unsigned char>(out[at - 1])) || out[at - 1] == '_');
                const size_t endAt = at + name.size();
                const bool after =
                    endAt < out.size() &&
                    (std::isalnum(static_cast<unsigned char>(out[endAt])) || out[endAt] == '_');
                result += out.substr(pos, at - pos);
                result += before || after ? name : "P" + name;
                pos = endAt;
            }
            out = std::move(result);
        }
        return out;
    }

    std::string StripFunctionSemicolons(const std::string& text) {
        std::string out;
        out.reserve(text.size());
        std::vector<bool> functionBody;
        int depth = 0;
        bool afterFunctionClose = false;
        for (size_t i = 0; i < text.size(); i++) {
            const char c = text[i];
            if (afterFunctionClose) {
                if (c == ';') {
                    afterFunctionClose = false;
                    continue;
                }
                if (!std::isspace(static_cast<unsigned char>(c)))
                    afterFunctionClose = false;
            }
            if (c == '{') {
                size_t j = out.size();
                while (j > 0 && std::isspace(static_cast<unsigned char>(out[j - 1])))
                    j--;
                functionBody.push_back(depth == 0 && j > 0 && out[j - 1] == ')');
                depth++;
            } else if (c == '}' && depth > 0) {
                depth--;
                const bool wasFunction = functionBody.back();
                functionBody.pop_back();
                if (wasFunction)
                    afterFunctionClose = true;
            }
            out += c;
        }
        return out;
    }

    std::string AttributesToUniforms(const std::string& text) {
        std::string out = text;
        for (const char* name : {"blockEntityId", "entityId", "currentRenderedItemId"}) {
            for (const char* kw : {"attribute", "in"}) {
                const std::string needle = std::string(kw) + " int " + name + ";";
                size_t at = 0;
                while ((at = out.find(needle, at)) != std::string::npos) {
                    const bool startOk = at == 0 || !(std::isalnum(static_cast<unsigned char>(out[at - 1])) ||
                                                      out[at - 1] == '_');
                    if (startOk)
                        out.replace(at, std::strlen(kw), "uniform");
                    at += 7;
                }
            }
        }
        return out;
    }

}
