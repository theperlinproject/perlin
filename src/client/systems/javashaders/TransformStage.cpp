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
    struct BuiltinUse {
        bool modelView = false, modelViewInv = false, proj = false, projInv = false, normalMat = false;
        bool textureMat = false, fogColor = false, fogDensity = false, fogStart = false, fogEnd = false,
             fogScale = false, colorMod = false;
        bool fogCoord = false, fragCoord = false, shadow2D = false, shadow2DLod = false, shadow2DProj = false;
        bool vertexIndex = false, frontColorIn = false;
        int fragData = 0;
        bool fragColor = false;
    };

    struct StageContext {
        Stage stage;
        const TransformOptions* options;
        std::string error;
        BuiltinUse use;
        VertexInputs vin;
        std::vector<UniformDecl> uniforms;
        std::vector<SamplerDecl> samplers;
        std::vector<InterfaceVar> inputs, outputs;
        std::vector<std::string> bodyDecls;
        std::set<std::string> userFunctions;
        std::vector<int> fragmentLocations;
    };

    StageResult TransformStage(Stage stage, const std::string& rawSource, const TransformOptions& options) {
        StageResult result;
        result.stage = stage;
        if (!options.preprocess) {
            result.ok = false;
            result.error = "no preprocessor available";
            return result;
        }
        int version = 120;
        bool compat = false;
        std::string body;
        ExtractVersion(rawSource, version, compat, body);

        std::string error;
        std::string source = BuildPrefix(options) + body;
        std::string pre = options.preprocess(source, stage, error);
        bool redefined = false, glRenamed = false, repaired = false, balanced = false;
        while (pre.empty() && !error.empty()) {
            if (!redefined && error.find("Macro redefined") != std::string::npos) {
                redefined = true;
                source = AllowRedefinition(source);
            } else if (!glRenamed && error.find("names beginning with \"GL_\"") != std::string::npos) {
                glRenamed = true;
                source = RenameGlMacros(source);
            } else if (!repaired && error.find("preprocessor evaluation") != std::string::npos) {
                repaired = true;
                source = RepairConditionals(source);
            } else if (!balanced && (error.find("mismatched statements") != std::string::npos ||
                                     error.find("missing #endif") != std::string::npos ||
                                     error.find("#else after #else") != std::string::npos)) {
                balanced = true;
                source = BalanceConditionals(source);
            } else {
                break;
            }
            pre = options.preprocess(source, stage, error);
        }
        if (pre.empty() && !error.empty()) {
            if (const char* dumpTo = std::getenv("JSHADER_PRE_DUMP"))
                std::ofstream(dumpTo, std::ios::binary) << source;
            result.ok = false;
            result.error = "preprocess: " + error;
            return result;
        }

        pre = AttributesToUniforms(pre);
        pre = StripFunctionSemicolons(pre);
        pre = DropRepeatedGlobalConsts(pre);
        pre = DeclareMissingBuiltins(pre);
        pre = ChunkOffsetSemantics(std::move(pre));
        pre = PolyfillExtensions(std::move(pre));
        std::vector<Tok> tokens = Lex(pre);
        for (Tok& tk : tokens) {
            if (tk.kind == Tok::Directive) {
                std::string d = tk.text;
                size_t a = d.find_first_not_of("# \t");
                const std::string name = a == std::string::npos ? std::string() : d.substr(a, 8);
                if (name.starts_with("version") || name.starts_with("extension") ||
                    name.starts_with("line") || name.starts_with("pragma")) {
                    tk.text.clear();
                    tk.kind = Tok::Punct;
                }
            }
        }
        for (size_t k = 0; k < tokens.size(); k++) {
            if (tokens[k].kind != Tok::Ident)
                continue;
            if (tokens[k].text == "highp" || tokens[k].text == "mediump" || tokens[k].text == "lowp") {
                tokens[k].text.clear();
                tokens[k].kind = Tok::Punct;
            } else if (tokens[k].text == "precision") {
                size_t e = k;
                while (e < tokens.size() && tokens[e].text != ";")
                    e++;
                for (size_t q = k; q <= e && q < tokens.size(); q++) {
                    tokens[q].text.clear();
                    tokens[q].kind = Tok::Punct;
                }
                k = e;
            }
        }
        {
            static const std::set<std::string, std::less<>> kLateBuiltins = {
                "packSnorm4x8",    "unpackSnorm4x8", "packUnorm4x8",    "unpackUnorm4x8", "packSnorm2x16",
                "unpackSnorm2x16", "packUnorm2x16",  "unpackUnorm2x16", "packHalf2x16",   "unpackHalf2x16"};
            std::set<std::string> userDefined;
            int depth = 0;
            for (size_t k = 0; k + 1 < tokens.size(); k++) {
                if (tokens[k].text == "{")
                    depth++;
                else if (tokens[k].text == "}")
                    depth--;
                if (depth == 0 && tokens[k].kind == Tok::Ident && tokens[k + 1].text == "(" && k > 0 &&
                    (IsType(tokens[k - 1].text) || tokens[k - 1].text == "void") &&
                    kLateBuiltins.contains(tokens[k].text))
                    userDefined.insert(tokens[k].text);
            }
            if (!userDefined.empty())
                for (Tok& tk : tokens)
                    if (tk.kind == Tok::Ident && userDefined.contains(tk.text))
                        tk.text = "iris_user_" + tk.text;
        }
        RenameShadowedSamplers(tokens);
        if (options.splitSamplers)
            SplitSamplerParams(tokens);
        const std::vector<Statement> statements = SplitStatements(tokens);

        StageContext ctx;
        ctx.stage = stage;
        ctx.options = &options;

        std::set<std::string> renameFunctions;
        if (version < 130) {
            for (const Statement& st : statements) {
                if (!st.function)
                    continue;
                size_t p = st.begin;
                while (p < st.end && tokens[p].text != "(")
                    p++;
                if (p > st.begin && tokens[p - 1].kind == Tok::Ident &&
                    Builtin450Functions().contains(tokens[p - 1].text))
                    renameFunctions.insert(tokens[p - 1].text);
            }
        }
        for (const Statement& st : statements) {
            if (!st.function)
                continue;
            size_t p = st.begin;
            while (p < st.end && tokens[p].text != "(")
                p++;
            if (p > st.begin && tokens[p - 1].kind == Tok::Ident)
                ctx.userFunctions.insert(tokens[p - 1].text);
        }
        const bool userDefinesTexture = ctx.userFunctions.contains("texture");

        std::set<std::string> declaredNames;
        for (size_t i = 1; i < tokens.size(); i++)
            if (tokens[i].kind == Tok::Ident && tokens[i - 1].kind == Tok::Ident &&
                (IsType(tokens[i - 1].text) || IsQualifier(tokens[i - 1].text))) {
                if (IsIrisVertexAttribute(tokens[i].text) && i >= 2 &&
                    (tokens[i - 2].text == "in" || tokens[i - 2].text == "attribute"))
                    continue;
                declaredNames.insert(tokens[i].text);
            }

        std::map<std::string, std::string> constInts;
        std::vector<std::string> out(tokens.size());
        std::set<size_t> lodClose;
        const auto closeOf = [&](size_t open) {
            int depth = 0;
            for (size_t k = open; k < tokens.size(); k++) {
                if (tokens[k].text == "(")
                    depth++;
                else if (tokens[k].text == ")" && --depth == 0)
                    return k;
            }
            return tokens.size() - 1;
        };
        const auto lodArgs = [&](size_t name) {
            int depth = 0, args = 1;
            for (size_t k = name + 1; k < tokens.size(); k++) {
                if (tokens[k].text == "(" || tokens[k].text == "[")
                    depth++;
                else if (tokens[k].text == ")" || tokens[k].text == "]") {
                    if (--depth == 0)
                        return args;
                } else if (depth == 1 && tokens[k].text == ",")
                    args++;
            }
            return 0;
        };
        for (size_t i = 0; i < tokens.size(); i++) {
            Tok& tk = tokens[i];
            if (tk.kind != Tok::Ident) {
                out[i] = tk.ws + tk.text;
                continue;
            }
            const std::string& id = tk.text;
            const bool nextCall = i + 1 < tokens.size() && tokens[i + 1].text == "(";
            const bool afterDot = i > 0 && tokens[i - 1].text == ".";
            std::string rep;
            if (afterDot) {
                rep = id;
            } else if (renameFunctions.contains(id)) {
                rep = "iris_" + id;
            } else if (!declaredNames.contains(id) &&
                       (id == "projectionMatrix" || id == "modelViewMatrix" || id == "normalMatrix" ||
                        id == "modelViewMatrixInverse" || id == "projectionMatrixInverse" ||
                        id == "textureMatrix" || id == "chunkOffset" || id == "vaPosition" ||
                        id == "vaColor" || id == "vaUV0" || id == "vaUV2" || id == "vaNormal")) {
                if (id == "projectionMatrix") {
                    ctx.use.proj = true;
                    rep = "iris_ProjMat";
                } else if (id == "modelViewMatrix") {
                    ctx.use.modelView = true;
                    rep = "iris_ModelViewMat";
                } else if (id == "normalMatrix") {
                    ctx.use.normalMat = true;
                    rep = "iris_NormalMat";
                } else if (id == "modelViewMatrixInverse") {
                    ctx.use.modelViewInv = true;
                    rep = "iris_ModelViewMatInverse";
                } else if (id == "projectionMatrixInverse") {
                    ctx.use.projInv = true;
                    rep = "iris_ProjMatInverse";
                } else if (id == "textureMatrix") {
                    ctx.use.textureMat = true;
                    rep = "iris_TextureMat[0]";
                } else if (id == "chunkOffset")
                    rep = "vec3(0.0)";
                else if (id == "vaPosition") {
                    ctx.vin.position = true;
                    rep = "iris_Position";
                } else if (id == "vaColor") {
                    ctx.vin.color = true;
                    rep = "iris_Color";
                } else if (id == "vaUV0") {
                    ctx.vin.uv0 = true;
                    rep = "iris_UV0";
                } else if (id == "vaUV2") {
                    ctx.vin.uv2 = true;
                    rep = "ivec2(iris_UV2)";
                } else {
                    ctx.vin.normal = true;
                    rep = "iris_Normal";
                }
            } else if (id == "gl_Vertex") {
                ctx.vin.position = true;
                rep = "vec4(iris_Position, 1.0)";
            } else if (id == "gl_Color" && stage == Stage::Fragment) {
                ctx.use.frontColorIn = true;
                rep = "iris_FrontColorIn";
            } else if (id == "gl_Color") {
                ctx.vin.color = true;
                ctx.use.colorMod = true;
                rep = "(iris_Color * iris_ColorModulator)";
            } else if (id == "gl_Normal") {
                ctx.vin.normal = true;
                rep = "iris_Normal";
            } else if (id == "gl_MultiTexCoord0") {
                ctx.vin.uv0 = true;
                rep = "vec4(iris_UV0, 0.0, 1.0)";
            } else if (id == "gl_MultiTexCoord1") {

                ctx.vin.uv2 = true;
                rep = "vec4(iris_UV2, 0.0, 1.0)";
            } else if (id == "gl_MultiTexCoord2") {
                ctx.vin.uv2 = true;
                rep = "vec4(iris_UV2, 0.0, 1.0)";
            } else if (id.starts_with("gl_MultiTexCoord")) {
                rep = "vec4(0.0, 0.0, 0.0, 1.0)";
            } else if (id == "gl_ModelViewMatrix") {
                ctx.use.modelView = true;
                rep = "iris_ModelViewMat";
            } else if (id == "gl_ModelViewMatrixInverse") {
                ctx.use.modelViewInv = true;
                rep = "iris_ModelViewMatInverse";
            } else if (id == "gl_ProjectionMatrix") {
                ctx.use.proj = true;
                rep = "iris_ProjMat";
            } else if (id == "gl_ProjectionMatrixInverse") {
                ctx.use.projInv = true;
                rep = "iris_ProjMatInverse";
            } else if (id == "gl_ModelViewProjectionMatrix") {
                ctx.use.modelView = ctx.use.proj = true;
                rep = "(iris_ProjMat * iris_ModelViewMat)";
            } else if (id == "gl_NormalMatrix") {
                ctx.use.normalMat = true;
                rep = "iris_NormalMat";
            } else if (id == "gl_TextureMatrix") {
                ctx.use.textureMat = true;
                rep = "iris_TextureMat";
            } else if (id == "ftransform" && nextCall) {
                ctx.use.modelView = ctx.use.proj = true;
                ctx.vin.position = true;
                rep = "(iris_ProjMat * iris_ModelViewMat * vec4(iris_Position, 1.0))";
                if (i + 2 < tokens.size() && tokens[i + 2].text == ")") {
                    out[i] = tk.ws + rep;
                    out[i + 1].clear();
                    out[i + 2].clear();
                    tokens[i + 1].text.clear();
                    tokens[i + 2].text.clear();
                    i += 2;
                    continue;
                }
            } else if (id == "gl_Fog" && i + 2 < tokens.size() && tokens[i + 1].text == ".") {
                const std::string field = tokens[i + 2].text;
                if (field == "color") {
                    ctx.use.fogColor = true;
                    rep = "iris_FogColor";
                } else if (field == "density") {
                    ctx.use.fogDensity = true;
                    rep = "iris_FogDensity";
                } else if (field == "start") {
                    ctx.use.fogStart = true;
                    rep = "iris_FogStart";
                } else if (field == "end") {
                    ctx.use.fogEnd = true;
                    rep = "iris_FogEnd";
                } else if (field == "scale") {
                    ctx.use.fogScale = true;
                    rep = "iris_FogScale";
                } else
                    rep = "0.0";
                out[i] = tk.ws + rep;
                out[i + 1].clear();
                out[i + 2].clear();
                tokens[i + 1].text.clear();
                tokens[i + 2].text.clear();
                i += 2;
                continue;
            } else if (id == "gl_FrontColor" && stage == Stage::Vertex) {
                rep = "iris_FrontColorSink";
            } else if (id == "gl_FogFragCoord") {
                ctx.use.fogCoord = true;
                rep = "iris_FogFragCoord";
            } else if (id == "gl_FragCoord") {
                ctx.use.fragCoord = true;
                rep = options.flipFragCoordY ? "iris_FragCoord" : "gl_FragCoord";
            } else if (id == "gl_FragData" && i + 3 < tokens.size() && tokens[i + 1].text == "[" &&
                       tokens[i + 3].text == "]") {
                const int idx = std::atoi(tokens[i + 2].text.c_str());
                ctx.use.fragData = std::max(ctx.use.fragData, idx + 1);
                out[i] = tk.ws + "iris_FragData" + std::to_string(idx);
                out[i + 1].clear();
                out[i + 2].clear();
                out[i + 3].clear();
                tokens[i + 1].text.clear();
                tokens[i + 2].text.clear();
                tokens[i + 3].text.clear();
                i += 3;
                continue;
            } else if (id == "gl_FragColor") {
                ctx.use.fragColor = true;
                ctx.use.fragData = std::max(ctx.use.fragData, 1);
                rep = "iris_FragData0";
            } else if (id == "gl_VertexID") {
                rep = "gl_VertexIndex";
            } else if (id == "gl_InstanceID") {
                rep = "gl_InstanceIndex";
            } else if (id == "shadow2D" && nextCall) {
                ctx.use.shadow2D = true;
                rep = "iris_shadow2D";
            } else if (id == "shadow2DLod" && nextCall) {
                ctx.use.shadow2DLod = true;
                rep = "iris_shadow2DLod";
            } else if (id == "shadow2DProj" && nextCall) {
                ctx.use.shadow2DProj = true;
                rep = "iris_shadow2DProj";
            } else if (options.explicitLod && stage == Stage::Fragment && nextCall &&
                       !ctx.userFunctions.contains(id) &&
                       (id == "texture2D" || (id == "texture" && !userDefinesTexture)) && lodArgs(i) == 2) {

                rep = "textureLod";
                lodClose.insert(closeOf(i + 1));
            } else if (TextureFunctionMap().contains(id) && nextCall && !ctx.userFunctions.contains(id)) {
                rep = TextureFunctionMap().at(id);
            } else if (id == "texture" && !nextCall && !userDefinesTexture) {
                rep = "iris_texture";
            } else if (NewKeywords().contains(id) && !nextCall) {
                if (id == "smooth") {
                    const bool qualifierUse = i + 1 < tokens.size() && tokens[i + 1].kind == Tok::Ident &&
                                              (IsType(tokens[i + 1].text) || IsQualifier(tokens[i + 1].text));
                    rep = qualifierUse ? id : "iris_kw_" + id;
                } else if (id == "sample" && i + 1 < tokens.size() && tokens[i + 1].kind == Tok::Ident &&
                           IsType(tokens[i + 1].text)) {
                    rep = id;
                } else if ((id == "buffer" || id == "shared" || id == "coherent" || id == "restrict" ||
                            id == "readonly" || id == "writeonly" || id == "patch") &&
                           i + 1 < tokens.size() && tokens[i + 1].kind == Tok::Ident) {

                    rep = id;
                } else {
                    rep = "iris_kw_" + id;
                }
            } else {
                rep = id;
            }
            out[i] = tk.ws + rep;
        }
        for (size_t k : lodClose)
            out[k] = ", 0.0" + out[k];

        std::string bodyText;
        std::map<std::string, int> arrayConsts;
        std::set<std::string> seenUniforms, seenSamplers;
        bool hasMain = false;
        std::string uniformBlockPlaceholder = "/*IRIS_UNIFORM_BLOCK*/";
        bool blockPlaced = false;
        std::vector<std::string> vertexAttribLines;
        std::set<std::string> userAttribNames;

        auto emitRange = [&](size_t a, size_t b) {
            std::string s;
            for (size_t k = a; k < b; k++)
                s += out[k];
            return s;
        };

        for (const Statement& st : statements) {
            if (st.function) {
                size_t p = st.begin;
                while (p < st.end && tokens[p].text != "(")
                    p++;
                std::string text = emitRange(st.begin, st.end);
                if (p > st.begin && tokens[p - 1].text == "main") {
                    hasMain = true;
                    size_t at = text.find("main");
                    if (at != std::string::npos)
                        text.replace(at, 4, "iris_user_main");
                }
                bodyText += text;
                continue;
            }
            if (tokens[st.begin].kind == Tok::Directive) {
                bodyText += out[st.begin];
                continue;
            }
            if (tokens[st.begin].text == "struct" && !st.function) {

                bodyText += "/*STRUCT_BEGIN*/" + emitRange(st.begin, st.end) + "/*STRUCT_END*/";
                continue;
            }
            const DeclInfo d = ParseDeclaration(tokens, st.begin, st.end);
            if (!d.valid) {
                bodyText += emitRange(st.begin, st.end);
                continue;
            }
            const bool isUniform = HasQualifier(d, "uniform");
            const bool isVarying = HasQualifier(d, "varying");
            const bool isAttribute = HasQualifier(d, "attribute");
            const bool isIn = HasQualifier(d, "in");
            const bool isOut = HasQualifier(d, "out");
            const bool isConst = HasQualifier(d, "const");

            if (isConst && !isUniform && d.type == "int") {
                for (const auto& n : d.names) {
                    int v = 0;
                    if (n.arraySize.empty() && ParseIntLiteral(StripSpace(n.init), v))
                        arrayConsts[n.name] = v;
                }
            }

            if (isUniform) {
                const std::string typeName = d.type == "texture" ? "iris_texture" : d.type;
                if (IsOpaqueType(d.type)) {
                    for (const auto& n : d.names) {
                        std::string name = n.name;
                        if (name == "texture")
                            name = "iris_texture";
                        if (!seenSamplers.insert(name).second)
                            continue;
                        SamplerDecl s;
                        s.name = name;
                        s.type = d.type;
                        s.image = d.type.starts_with("image") || d.type.starts_with("iimage") ||
                                  d.type.starts_with("uimage");
                        s.imageFormat = LayoutWithout(d.layout, "binding");

                        for (const char* q : {"readonly", "writeonly", "coherent", "volatile", "restrict"})
                            if (HasQualifier(d, q))
                                s.qualifiers += std::string(q) + " ";
                        ctx.samplers.push_back(s);
                    }
                    bodyText += "/*SAMPLERS*/";
                    continue;
                }
                for (const auto& n : d.names) {
                    if (!seenUniforms.insert(n.name).second)
                        continue;
                    UniformDecl u;
                    u.name = n.name;
                    u.type = typeName;
                    u.arraySize = n.arraySize;
                    u.arrayCount = n.arraySize.empty() ? 0 : EvalSize(n.arraySize, arrayConsts);
                    if (!n.arraySize.empty() && u.arrayCount < 0) {
                        result.ok = false;
                        result.error =
                            "uniform array size is not a constant: " + n.name + "[" + n.arraySize + "]";
                    }
                    ctx.uniforms.push_back(u);
                }
                if (!blockPlaced) {
                    blockPlaced = true;
                    bodyText += uniformBlockPlaceholder;
                }
                continue;
            }

            bool toFragmentOut = false;
            const bool vertexStage = stage == Stage::Vertex;
            if (isAttribute || (vertexStage && isIn)) {
                std::string layoutRest = d.layout;
                int loc = -1;
                layoutRest = LayoutWithout(d.layout, "location", &loc);
                for (const auto& n : d.names) {
                    if (IsIrisVertexAttribute(n.name))
                        continue;
                    InterfaceVar v;
                    v.name = n.name;
                    v.type = d.type;
                    v.arrayCount = n.arraySize.empty() ? 0 : EvalSize(n.arraySize, arrayConsts);
                    v.location = loc;
                    ctx.inputs.push_back(v);
                    userAttribNames.insert(n.name);
                    if (n.name == "mc_Entity")
                        ctx.vin.mcEntity = true;
                    else if (n.name == "mc_midTexCoord")
                        ctx.vin.mcMidTexCoord = true;
                    else if (n.name == "at_tangent")
                        ctx.vin.atTangent = true;
                    else if (n.name == "at_midBlock")
                        ctx.vin.atMidBlock = true;
                }
                bodyText += "/*ATTR*/";
                continue;
            }
            if (isVarying) {
                toFragmentOut = false;
            }
            const bool outputDecl = isOut || (isVarying && vertexStage);
            const bool inputDecl = isIn || (isVarying && !vertexStage);
            if (outputDecl || inputDecl) {
                int loc = -1;
                LayoutWithout(d.layout, "location", &loc);
                std::string interp;
                for (const std::string& q : d.qualifiers)
                    if (q == "flat" || q == "centroid" || q == "noperspective" || q == "smooth")
                        interp = q == "smooth" ? "" : q;
                for (const auto& n : d.names) {
                    InterfaceVar v;
                    v.name = n.name;
                    v.type = d.type;
                    v.arrayCount = n.arraySize.empty() ? 0 : EvalSize(n.arraySize, arrayConsts);
                    v.interpolation = interp;
                    v.location = loc;
                    if (stage == Stage::Fragment && outputDecl)
                        ctx.outputs.push_back(v);
                    else if (outputDecl)
                        ctx.outputs.push_back(v);
                    else
                        ctx.inputs.push_back(v);
                }
                bodyText += outputDecl ? (stage == Stage::Fragment ? "/*FRAGOUT*/" : "/*VARYING_OUT*/")
                                       : "/*VARYING_IN*/";
                continue;
            }
            (void)toFragmentOut;
            bodyText += emitRange(st.begin, st.end);
        }
        if (!hasMain) {
            result.ok = false;
            result.error = "no main()";
        }

        result.uniforms = ctx.uniforms;
        result.samplers = ctx.samplers;
        result.inputs = ctx.inputs;
        result.outputs = ctx.outputs;
        result.vertexInputs = ctx.vin;
        result.glsl = bodyText;

        auto addBuiltin = [&](bool used, const char* name) {
            if (!used)
                return;
            for (const UniformDecl& b : BuiltinUniformDecls())
                if (b.name == name) {
                    for (const UniformDecl& u : result.uniforms)
                        if (u.name == name)
                            return;
                    result.uniforms.push_back(b);
                }
        };
        addBuiltin(ctx.use.modelView, "iris_ModelViewMat");
        addBuiltin(ctx.use.modelViewInv, "iris_ModelViewMatInverse");
        addBuiltin(ctx.use.proj, "iris_ProjMat");
        addBuiltin(ctx.use.projInv, "iris_ProjMatInverse");
        addBuiltin(ctx.use.normalMat, "iris_NormalMat");
        addBuiltin(ctx.use.textureMat, "iris_TextureMat");
        addBuiltin(ctx.use.fogColor, "iris_FogColor");
        addBuiltin(ctx.use.fogDensity, "iris_FogDensity");
        addBuiltin(ctx.use.fogStart, "iris_FogStart");
        addBuiltin(ctx.use.fogEnd, "iris_FogEnd");
        addBuiltin(ctx.use.fogScale, "iris_FogScale");
        addBuiltin(ctx.use.colorMod, "iris_ColorModulator");
        addBuiltin(options.flipFragCoordY && ctx.use.fragCoord, "iris_ViewHeight");

        std::string flags;
        if (ctx.use.fogCoord)
            flags += "FOGCOORD;";
        if (ctx.use.frontColorIn)
            flags += "FRONTCOLOR;";
        if (ctx.use.fragCoord)
            flags += "FRAGCOORD;";
        if (ctx.use.shadow2D)
            flags += "SHADOW2D;";
        if (ctx.use.shadow2DLod)
            flags += "SHADOW2DLOD;";
        if (ctx.use.shadow2DProj)
            flags += "SHADOW2DPROJ;";
        if (ctx.use.fragData)
            flags += "FRAGDATA=" + std::to_string(ctx.use.fragData) + ";";
        result.glsl = "/*FLAGS:" + flags + "*/" + result.glsl;
        return result;
    }

    bool HasFlag(const std::string& glsl, const std::string& flag) {
        const size_t end = glsl.find("*/");
        if (end == std::string::npos)
            return false;
        return glsl.substr(0, end).contains(flag);
    }

    int FlagNumber(const std::string& glsl, const std::string& flag) {
        const size_t end = glsl.find("*/");
        const size_t at = glsl.find(flag + "=");
        if (end == std::string::npos || at == std::string::npos || at > end)
            return 0;
        return std::atoi(glsl.c_str() + at + flag.size() + 1);
    }

    std::string StripFlags(const std::string& glsl) {
        if (glsl.compare(0, 9, "/*FLAGS:") != 0)
            return glsl;
        const size_t end = glsl.find("*/");
        return end == std::string::npos ? glsl : glsl.substr(end + 2);
    }

}
