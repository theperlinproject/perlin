#pragma once
#include "client/systems/javashaders/Transform.hpp"
#include "client/systems/javashaders/GlslTokens.hpp"
#include <map>
#include <unordered_set>

namespace perlin::jshader::transform {
    using glsl::Tok;
    using glsl::IsIdChar;
    using glsl::IsIdStart;
    using glsl::IsOpaqueType;
    using glsl::IsQualifier;
    using glsl::IsType;
    using glsl::Join;
    using glsl::Lex;

    struct VaryingPiece {
        std::string suffix, type, access;
    };

    struct Statement {
        size_t begin = 0, end = 0;
        bool function = false;
    };

    struct DeclInfo {
        std::vector<std::string> qualifiers;
        std::string layout;
        std::string type;
        struct Name {
            std::string name;
            std::string arraySize;
            std::string init;
        };
        std::vector<Name> names;
        bool valid = false;
    };

    int TypeSlots(const std::string& type);
    int StructSlots(const std::string& source, const std::string& name, int depth = 0);
    bool IsPlainVaryingType(const std::string& t);
    std::vector<VaryingPiece> FlattenVarying(const std::string& source, const std::string& type);
    const std::map<std::string, std::string>& TextureFunctionMap();
    const std::unordered_set<std::string>& NewKeywords();
    const std::unordered_set<std::string>& Builtin450Functions();
    void SplitSamplerParams(std::vector<Tok>& t);
    std::string HoistStructs(std::string& body);
    std::vector<Statement> SplitStatements(const std::vector<Tok>& t);
    bool ParseIntLiteral(const std::string& s, int& out);
    std::string StripSpace(const std::string& s);
    DeclInfo ParseDeclaration(const std::vector<Tok>& t, size_t begin, size_t end);
    bool HasQualifier(const DeclInfo& d, const char* q);
    std::string LayoutWithout(const std::string& layout, const char* key, int* value = nullptr);
    std::string BuildPrefix(const TransformOptions& options);
    bool ExtractVersion(const std::string& src, int& version, bool& compat, std::string& body);
    int EvalSize(const std::string& expr, const std::map<std::string, int>& consts);
    std::string AllowRedefinition(const std::string& text);
    std::string DropRepeatedGlobalConsts(const std::string& text);
    bool UsesWord(const std::string& text, const std::string& name);
    std::string DeclareMissingBuiltins(const std::string& text);
    std::string ChunkOffsetSemantics(std::string text);
    std::string PolyfillExtensions(std::string text);
    std::string BalanceConditionals(const std::string& text);
    std::string RepairConditionals(const std::string& text);
    bool IsIrisVertexAttribute(const std::string& name);
    std::string RenameGlMacros(const std::string& text);
    std::string StripFunctionSemicolons(const std::string& text);
    std::string AttributesToUniforms(const std::string& text);
    StageResult TransformStage(Stage stage, const std::string& rawSource, const TransformOptions& options);
    bool HasFlag(const std::string& glsl, const std::string& flag);
    int FlagNumber(const std::string& glsl, const std::string& flag);
    std::string StripFlags(const std::string& glsl);
    std::string SharedPrelude(StageResult& r, const TransformOptions& options,
                              const std::map<std::string, int>& samplerBindings);
    std::string RepackBlockComponents(const std::string& text);

}
