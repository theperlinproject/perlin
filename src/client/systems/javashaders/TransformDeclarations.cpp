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
    void SplitSamplerParams(std::vector<Tok>& t) {
        std::set<std::string> globals;
        for (size_t i = 0; i < t.size(); i++) {
            if (t[i].kind != Tok::Ident || t[i].text != "uniform")
                continue;
            bool opaque = false;
            for (size_t k = i + 1; k < t.size() && t[k].text != ";"; k++) {
                if (t[k].kind != Tok::Ident)
                    continue;
                if (IsOpaqueType(t[k].text) && !t[k].text.starts_with("image"))
                    opaque = true;
                else if (opaque && !IsQualifier(t[k].text) && !IsType(t[k].text) && t[k].text != "texture")
                    globals.insert(t[k].text);
            }
        }
        const auto samplerType = [](const std::string& x) {
            return IsOpaqueType(x) && x.contains("sampler");
        };
        struct Fn {
            std::vector<int> params;
        };
        std::map<std::string, Fn> fns;
        std::set<std::string> paramNames;
        struct Def {
            size_t open, close, bodyEnd;
            std::vector<std::pair<size_t, size_t>> params;
        };
        std::vector<Def> defs;
        const auto returnType = [&](size_t i) {
            if (i == 0)
                return false;
            size_t j = i - 1;
            if (t[j].text == "]") {
                while (j > 0 && t[j].text != "[")
                    j--;
                if (j == 0)
                    return false;
                j--;
            }
            return IsType(t[j].text) || t[j].text == "void";
        };
        int brace = 0;
        for (size_t i = 0; i + 1 < t.size(); i++) {
            if (t[i].text == "{")
                brace++;
            else if (t[i].text == "}")
                brace--;
            if (brace != 0 || t[i].kind != Tok::Ident || t[i + 1].text != "(" || !returnType(i))
                continue;

            Def d{i + 1, 0, 0, {}};
            int depth = 0, index = 0;
            size_t k = i + 1;
            bool any = false;
            std::vector<int> positions;
            size_t typeTok = 0;
            for (; k < t.size(); k++) {
                if (t[k].text == "(")
                    depth++;
                else if (t[k].text == ")" && --depth == 0)
                    break;
                else if (depth == 1 && t[k].text == ",")
                    index++;
                else if (depth == 1 && t[k].kind == Tok::Ident && samplerType(t[k].text)) {
                    typeTok = k;
                    if (k + 1 < t.size() && t[k + 1].kind == Tok::Ident) {
                        d.params.emplace_back(k, k + 1);
                        positions.push_back(index);
                        any = true;
                    }
                }
            }
            (void)typeTok;
            if (!any)
                continue;
            d.close = k;
            size_t e = k + 1;
            if (e < t.size() && t[e].text == "{") {
                int b = 0;
                for (; e < t.size(); e++) {
                    if (t[e].text == "{")
                        b++;
                    else if (t[e].text == "}" && --b == 0)
                        break;
                }
                e++;
            }
            d.bodyEnd = std::min(e, t.size());
            fns[t[i].text].params = positions;
            for (const auto& pr : d.params)
                paramNames.insert(t[pr.second].text);
            defs.push_back(d);
        }
        if (defs.empty())
            return;

        for (size_t i = 0; i + 1 < t.size(); i++) {
            if (t[i].kind != Tok::Ident || t[i + 1].text != "(")
                continue;
            const auto it = fns.find(t[i].text);
            if (it == fns.end() || returnType(i))
                continue;
            int depth = 0, index = 0;
            size_t argStart = i + 2;
            for (size_t k = i + 1; k < t.size(); k++) {
                const bool last = t[k].text == ")" && depth == 1;
                if (t[k].text == "(" || t[k].text == "[")
                    depth++;
                else if ((t[k].text == ")" || t[k].text == "]") && --depth == 0) {
                    if (std::ranges::find(it->second.params, index) != it->second.params.end() &&
                        k == argStart + 1) {
                        Tok& a = t[argStart];
                        if (a.kind == Tok::Ident &&
                            (globals.contains(a.text) || paramNames.contains(a.text) ||
                             a.text == "iris_texture" || a.text == "texture"))
                            a.text = (a.text == "texture" ? std::string("iris_texture") : a.text) +
                                     "_iris_t, " +
                                     (a.text == "texture" ? std::string("iris_texture") : a.text) + "_iris_s";
                    }
                    break;
                }
                if (depth == 1 && (t[k].text == "," || last)) {
                    if (std::ranges::find(it->second.params, index) != it->second.params.end() &&
                        k == argStart + 1) {
                        Tok& a = t[argStart];
                        if (a.kind == Tok::Ident &&
                            (globals.contains(a.text) || paramNames.contains(a.text) ||
                             a.text == "iris_texture" || a.text == "texture"))
                            a.text = (a.text == "texture" ? std::string("iris_texture") : a.text) +
                                     "_iris_t, " +
                                     (a.text == "texture" ? std::string("iris_texture") : a.text) + "_iris_s";
                    }
                    index++;
                    argStart = k + 1;
                }
            }
        }
        for (const Def& d : defs) {
            for (const auto& pr : d.params) {
                const std::string type = t[pr.first].text, name = t[pr.second].text;
                std::string texture = type;
                const bool shadow =
                    texture.size() > 6 && texture.compare(texture.size() - 6, 6, "Shadow") == 0;
                if (shadow)
                    texture.erase(texture.size() - 6);
                texture.replace(texture.find("sampler"), 7, "texture");

                int depth = 0, shadowedFrom = -1, pendingShadow = -1;
                for (size_t k = d.close; k < d.bodyEnd; k++) {
                    if (t[k].text == "{") {
                        depth++;
                    } else if (t[k].text == "}") {
                        depth--;
                        if (shadowedFrom >= 0 && depth < shadowedFrom)
                            shadowedFrom = -1;
                    } else if (t[k].text == ";" && pendingShadow >= 0 && depth == pendingShadow) {
                        shadowedFrom = pendingShadow;
                        pendingShadow = -1;
                    }
                    if (t[k].kind != Tok::Ident || t[k].text != name)
                        continue;
                    if (shadowedFrom < 0 && pendingShadow < 0 && depth > 0 && k > 0 &&
                        t[k - 1].kind == Tok::Ident && IsType(t[k - 1].text) && !samplerType(t[k - 1].text)) {
                        pendingShadow = depth;
                        continue;
                    }
                    if (shadowedFrom >= 0)
                        continue;
                    t[k].text = type + "(" + name + "_iris_t, " + name + "_iris_s)";
                }
                t[pr.first].text = texture;
                t[pr.second].text = name + "_iris_t, " + std::string(shadow ? "samplerShadow " : "sampler ") +
                                    name + "_iris_s";
            }
        }
    }

    std::string HoistStructs(std::string& body) {
        std::string structs;
        for (;;) {
            const size_t a = body.find("/*STRUCT_BEGIN*/");
            if (a == std::string::npos)
                break;
            const size_t b = body.find("/*STRUCT_END*/", a);
            if (b == std::string::npos)
                break;
            structs += body.substr(a + 16, b - a - 16) + "\n";
            body.erase(a, b + 14 - a);
        }
        return structs;
    }

    std::vector<Statement> SplitStatements(const std::vector<Tok>& t) {
        std::vector<Statement> out;
        size_t i = 0;
        while (i < t.size()) {
            if (t[i].kind == Tok::Directive) {
                out.push_back({i, i + 1, false});
                i++;
                continue;
            }
            if (t[i].text.empty()) {
                i++;
                continue;
            }
            const size_t start = i;
            int paren = 0, bracket = 0;
            bool sawParen = false;
            bool finished = false;
            while (i < t.size() && !finished) {
                const std::string& x = t[i].text;
                if (t[i].kind == Tok::Directive)
                    break;
                if (x == "(") {
                    paren++;
                    sawParen = true;
                } else if (x == ")")
                    paren--;
                else if (x == "[")
                    bracket++;
                else if (x == "]")
                    bracket--;
                else if (x == ";" && paren == 0 && bracket == 0) {
                    i++;
                    out.push_back({start, i, false});
                    finished = true;
                    break;
                } else if (x == "{" && paren == 0) {
                    const bool isFunction = sawParen && i > start && t[i - 1].text == ")";
                    int depth = 0;
                    size_t k = i;
                    for (; k < t.size(); k++) {
                        if (t[k].text == "{")
                            depth++;
                        else if (t[k].text == "}") {
                            depth--;
                            if (depth == 0) {
                                k++;
                                break;
                            }
                        }
                    }
                    i = k;
                    if (isFunction) {
                        out.push_back({start, i, true});
                        finished = true;
                        break;
                    }
                    continue;
                }
                i++;
            }
            if (!finished && i > start)
                out.push_back({start, i, false});
        }
        return out;
    }

    static size_t MatchClose(const std::vector<Tok>& t, size_t open) {
        const std::string o = t[open].text;
        const std::string c = o == "(" ? ")" : o == "[" ? "]" : "}";
        int depth = 0;
        for (size_t i = open; i < t.size(); i++) {
            if (t[i].text == o)
                depth++;
            else if (t[i].text == c) {
                depth--;
                if (depth == 0)
                    return i;
            }
        }
        return t.size();
    }

    bool ParseIntLiteral(const std::string& s, int& out) {
        if (s.empty())
            return false;
        char* end = nullptr;
        const long v = std::strtol(s.c_str(), &end, 0);
        while (end && *end && (*end == 'u' || *end == 'U'))
            end++;
        if (end == s.c_str() || (end && *end))
            return false;
        out = static_cast<int>(v);
        return true;
    }

    std::string StripSpace(const std::string& s) {
        std::string out;
        for (char c : s)
            if (!std::isspace(static_cast<unsigned char>(c)))
                out += c;
        return out;
    }

    DeclInfo ParseDeclaration(const std::vector<Tok>& t, size_t begin, size_t end) {
        DeclInfo d;
        size_t i = begin;
        while (i < end) {
            const std::string& x = t[i].text;
            if (x == "layout" && i + 1 < end && t[i + 1].text == "(") {
                const size_t close = MatchClose(t, i + 1);
                d.layout = Join(t, i + 2, close);
                i = close + 1;
                continue;
            }
            if (t[i].kind == Tok::Ident && IsQualifier(x)) {
                d.qualifiers.push_back(x);
                i++;
                continue;
            }
            break;
        }
        if (i >= end || t[i].kind != Tok::Ident)
            return d;
        if (t[i].text == "struct")
            return d;
        d.type = t[i].text;
        i++;
        std::string typeArray;
        if (i < end && t[i].text == "[") {
            const size_t close = MatchClose(t, i);
            typeArray = StripSpace(Join(t, i + 1, close));
            i = close + 1;
        }
        while (i < end) {
            if (t[i].kind != Tok::Ident)
                return d;
            DeclInfo::Name n;
            n.name = t[i].text;
            n.arraySize = typeArray;
            i++;
            while (i < end && t[i].text == "[") {
                const size_t close = MatchClose(t, i);
                n.arraySize = StripSpace(Join(t, i + 1, close));
                i = close + 1;
            }
            if (i < end && t[i].text == "=") {
                i++;
                size_t k = i;
                int depth = 0;
                for (; k < end; k++) {
                    if (t[k].text == "(" || t[k].text == "[" || t[k].text == "{")
                        depth++;
                    else if (t[k].text == ")" || t[k].text == "]" || t[k].text == "}")
                        depth--;
                    else if ((t[k].text == "," || t[k].text == ";") && depth == 0)
                        break;
                }
                n.init = Join(t, i, k);
                i = k;
            }
            d.names.push_back(n);
            if (i < end && t[i].text == ",") {
                i++;
                continue;
            }
            break;
        }
        d.valid = !d.names.empty();
        return d;
    }

    bool HasQualifier(const DeclInfo& d, const char* q) {
        return std::ranges::find(d.qualifiers, q) != d.qualifiers.end();
    }

    std::string LayoutWithout(const std::string& layout, const char* key, int* value) {
        std::vector<std::string> parts;
        std::string cur;
        for (char c : layout) {
            if (c == ',') {
                parts.push_back(cur);
                cur.clear();
            } else
                cur += c;
        }
        if (!cur.empty())
            parts.push_back(cur);
        std::string out;
        for (const std::string& p : parts) {
            const std::string s = StripSpace(p);
            if (s.compare(0, std::char_traits<char>::length(key), key) == 0 &&
                s.size() > std::char_traits<char>::length(key) &&
                s[std::char_traits<char>::length(key)] == '=') {
                if (value)
                    *value = std::atoi(s.c_str() + std::char_traits<char>::length(key) + 1);
                continue;
            }
            if (!s.empty()) {
                if (!out.empty())
                    out += ", ";
                out += s;
            }
        }
        return out;
    }

}
