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
    int TypeSlots(const std::string& type) {
        if (type == "mat2" || type == "mat2x2" || type == "mat2x3" || type == "mat2x4")
            return 2;
        if (type == "mat3" || type == "mat3x2" || type == "mat3x3" || type == "mat3x4")
            return 3;
        if (type == "mat4" || type == "mat4x2" || type == "mat4x3" || type == "mat4x4")
            return 4;
        if (type == "dvec3" || type == "dvec4")
            return 2;
        return 1;
    }

    int StructSlots(const std::string& source, const std::string& name, int depth) {
        if (depth > 4)
            return 0;
        static const std::regex kBlock(R"(\bstruct\s+(\w+)\s*\{([^}]*)\})");
        for (auto it = std::sregex_iterator(source.begin(), source.end(), kBlock);
             it != std::sregex_iterator(); ++it) {
            if ((*it)[1].str() != name)
                continue;
            int total = 0;
            std::stringstream members((*it)[2].str());
            std::string decl;
            while (std::getline(members, decl, ';')) {
                std::istringstream words(decl);
                std::string type, word;
                std::vector<std::string> parts;
                while (words >> word)
                    parts.push_back(word);
                while (!parts.empty() &&
                       (parts.front() == "flat" || parts.front() == "highp" || parts.front() == "mediump" ||
                        parts.front() == "lowp" || parts.front() == "smooth" || parts.front() == "const"))
                    parts.erase(parts.begin());
                if (parts.size() < 2)
                    continue;
                type = parts[0];
                std::string rest;
                for (size_t i = 1; i < parts.size(); i++)
                    rest += parts[i] + " ";
                int per = TypeSlots(type);
                if (per == 1)
                    if (const int nested = StructSlots(source, type, depth + 1); nested > 0)
                        per = nested;
                std::stringstream names(rest);
                std::string one;
                while (std::getline(names, one, ',')) {
                    int count = 1;
                    if (const size_t b = one.find('['); b != std::string::npos)
                        count = std::max(1, std::atoi(one.c_str() + b + 1));
                    total += per * count;
                }
            }
            return total;
        }
        return 0;
    }

    static std::string StripGlslComments(std::string text) {
        for (size_t at = text.find("/*"); at != std::string::npos; at = text.find("/*", at)) {
            const size_t end = text.find("*/", at + 2);
            text.erase(at, end == std::string::npos ? std::string::npos : end + 2 - at);
        }
        for (size_t at = text.find("//"); at != std::string::npos; at = text.find("//", at)) {
            const size_t end = text.find('\n', at);
            text.erase(at, end == std::string::npos ? std::string::npos : end - at);
        }
        return text;
    }

    bool IsPlainVaryingType(const std::string& t) {
        static const std::set<std::string> ok = {"float", "vec2", "vec3",  "vec4",  "int",   "ivec2", "ivec3",
                                                 "ivec4", "uint", "uvec2", "uvec3", "uvec4", "bool"};
        return ok.contains(t);
    }

    std::vector<VaryingPiece> FlattenVarying(const std::string& source, const std::string& type) {
        std::vector<VaryingPiece> out;
        if (type.starts_with("mat")) {
            int cols = 0, rows = 0;
            if (type.size() == 4) {
                cols = rows = type[3] - '0';
            } else if (type.size() == 6 && type[4] == 'x') {
                cols = type[3] - '0';
                rows = type[5] - '0';
            }
            if (cols < 2 || cols > 4 || rows < 2 || rows > 4)
                return {};
            for (int c = 0; c < cols; c++)
                out.push_back(
                    {"c" + std::to_string(c), "vec" + std::to_string(rows), "[" + std::to_string(c) + "]"});
            return out;
        }
        static const std::regex kBlock(R"(\bstruct\s+(\w+)\s*\{([^}]*)\})");
        for (auto it = std::sregex_iterator(source.begin(), source.end(), kBlock);
             it != std::sregex_iterator(); ++it) {
            if ((*it)[1].str() != type)
                continue;
            std::string body = StripGlslComments((*it)[2].str());
            std::stringstream members(body);
            std::string decl;
            while (std::getline(members, decl, ';')) {
                std::istringstream words(decl);
                std::vector<std::string> parts;
                for (std::string w; words >> w;)
                    parts.push_back(w);
                while (!parts.empty() &&
                       (parts.front() == "flat" || parts.front() == "highp" || parts.front() == "mediump" ||
                        parts.front() == "lowp" || parts.front() == "smooth" || parts.front() == "const"))
                    parts.erase(parts.begin());
                if (parts.empty())
                    continue;
                if (parts.size() < 2 || !IsPlainVaryingType(parts[0]))
                    return {};
                std::string rest;
                for (size_t i = 1; i < parts.size(); i++)
                    rest += parts[i];
                std::stringstream names(rest);
                for (std::string one; std::getline(names, one, ',');) {
                    if (one.empty() || one.contains('['))
                        return {};
                    out.push_back({one, parts[0], "." + one});
                }
            }
            return out;
        }
        return {};
    }

    const std::map<std::string, std::string>& TextureFunctionMap() {
        static const std::map<std::string, std::string> m = {{"texture1D", "texture"},
                                                             {"texture2D", "texture"},
                                                             {"texture3D", "texture"},
                                                             {"textureCube", "texture"},
                                                             {"texture1DLod", "textureLod"},
                                                             {"texture2DLod", "textureLod"},
                                                             {"texture3DLod", "textureLod"},
                                                             {"textureCubeLod", "textureLod"},
                                                             {"texture1DProj", "textureProj"},
                                                             {"texture2DProj", "textureProj"},
                                                             {"texture3DProj", "textureProj"},
                                                             {"texture2DProjLod", "textureProjLod"},
                                                             {"texture2DGrad", "textureGrad"},
                                                             {"texture3DGrad", "textureGrad"},
                                                             {"texelFetch2D", "texelFetch"},
                                                             {"texelFetch3D", "texelFetch"},
                                                             {"texelFetch1D", "texelFetch"},
                                                             {"textureSize2D", "textureSize"},
                                                             {"textureSize3D", "textureSize"},

                                                             {"texture2DGradARB", "textureGrad"},
                                                             {"texture3DGradARB", "textureGrad"},
                                                             {"textureCubeGradARB", "textureGrad"},
                                                             {"texture2DLodARB", "textureLod"},
                                                             {"texture3DLodARB", "textureLod"},
                                                             {"textureCubeLodARB", "textureLod"},
                                                             {"texture2DProjLodARB", "textureProjLod"},
                                                             {"texture2DProjGradARB", "textureProjGrad"},
                                                             {"texture1DGradARB", "textureGrad"},
                                                             {"texture1DLodARB", "textureLod"},
                                                             {"texture2DGradEXT", "textureGrad"},
                                                             {"texture2DLodEXT", "textureLod"},
                                                             {"textureCubeLodEXT", "textureLod"},
                                                             {"textureCubeGradEXT", "textureGrad"},
                                                             {"texture2DProjGrad", "textureProjGrad"},
                                                             {"texture1DGrad", "textureGrad"},
                                                             {"textureCubeGrad", "textureGrad"},
                                                             {"texture1DProjLod", "textureProjLod"},
                                                             {"texture3DProjLod", "textureProjLod"},
                                                             {"textureSize1D", "textureSize"},
                                                             {"textureSizeCube", "textureSize"},
                                                             {"texture2DArray", "texture"},
                                                             {"texture2DArrayLod", "textureLod"}};
        return m;
    }

    const std::unordered_set<std::string>& NewKeywords() {
        static const std::unordered_set<std::string> s = {
            "sample",   "input",      "output",    "filter",    "common",   "partition", "active",
            "buffer",   "patch",      "shared",    "coherent",  "restrict", "readonly",  "writeonly",
            "resource", "subroutine", "interface", "inline",    "noinline", "public",    "static",
            "extern",   "external",   "packed",    "template",  "this",     "union",     "enum",
            "typedef",  "class",      "using",     "namespace", "cast",     "goto",      "long",
            "short",    "half",       "fixed",     "unsigned",  "sizeof",   "superp",    "row_major",
            "smooth"};
        return s;
    }

    const std::unordered_set<std::string>& Builtin450Functions() {
        static const std::unordered_set<std::string> s = {"round",
                                                          "roundEven",
                                                          "trunc",
                                                          "sinh",
                                                          "cosh",
                                                          "tanh",
                                                          "asinh",
                                                          "acosh",
                                                          "atanh",
                                                          "isnan",
                                                          "isinf",
                                                          "transpose",
                                                          "inverse",
                                                          "determinant",
                                                          "outerProduct",
                                                          "modf",
                                                          "frexp",
                                                          "ldexp",
                                                          "fma",
                                                          "findLSB",
                                                          "findMSB",
                                                          "bitCount",
                                                          "mix",
                                                          "smoothstep",
                                                          "step",
                                                          "clamp",
                                                          "lessThan",
                                                          "greaterThan",
                                                          "equal",
                                                          "notEqual",
                                                          "any",
                                                          "all",
                                                          "not",
                                                          "dFdx",
                                                          "dFdy",
                                                          "fwidth",
                                                          "noise1",
                                                          "noise2",
                                                          "noise3",
                                                          "noise4",
                                                          "reflect",
                                                          "refract",
                                                          "faceforward",
                                                          "distance",
                                                          "length",
                                                          "normalize",
                                                          "cross",
                                                          "dot",
                                                          "pow",
                                                          "exp",
                                                          "log",
                                                          "exp2",
                                                          "log2",
                                                          "sqrt",
                                                          "inversesqrt",
                                                          "abs",
                                                          "sign",
                                                          "floor",
                                                          "ceil",
                                                          "fract",
                                                          "mod",
                                                          "min",
                                                          "max",
                                                          "radians",
                                                          "degrees",
                                                          "sin",
                                                          "cos",
                                                          "tan",
                                                          "asin",
                                                          "acos",
                                                          "atan",
                                                          "texture",
                                                          "textureLod",
                                                          "textureProj",
                                                          "textureGrad",
                                                          "texelFetch",
                                                          "textureSize",
                                                          "packUnorm4x8",
                                                          "unpackUnorm4x8",
                                                          "packHalf2x16",
                                                          "unpackHalf2x16",
                                                          "uaddCarry",
                                                          "usubBorrow",
                                                          "bitfieldExtract",
                                                          "bitfieldInsert",
                                                          "bitfieldReverse",
                                                          "floatBitsToInt",
                                                          "floatBitsToUint",
                                                          "intBitsToFloat",
                                                          "uintBitsToFloat"};
        return s;
    }

}
