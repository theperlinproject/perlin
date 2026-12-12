#include "client/ui/UiReference.hpp"
#include <deque>
#include <optional>
#include "client/ui/JsonUi.hpp"
#include "client/systems/text/FormatColors.hpp"
#include "client/ui/UiExpr.hpp"
#include "util/FileIo.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

namespace perlin::ui {
    namespace reference {
        std::string SplitName(const std::string& key, std::string* ref) {
            const size_t at = key.find('@');
            if (at == std::string::npos) {
                if (ref)
                    ref->clear();
                return key;
            }
            if (ref)
                *ref = key.substr(at + 1);
            return key.substr(0, at);
        }

    }
    using reference::SplitName;
    namespace {
        std::string QuickNamespace(const std::string& path) {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return {};
            char buffer[4096];
            in.read(buffer, sizeof(buffer));
            const std::string head(buffer, static_cast<size_t>(in.gcount()));
            size_t pos = 0;
            while ((pos = head.find("\"namespace\"", pos)) != std::string::npos) {
                size_t i = pos + 11;
                while (i < head.size() && (head[i] == ' ' || head[i] == '\t' || head[i] == ':'))
                    i++;
                if (i < head.size() && head[i] == '"') {
                    const size_t end = head.find('"', i + 1);
                    if (end != std::string::npos)
                        return head.substr(i + 1, end - i - 1);
                }
                pos += 11;
            }

            in.clear();
            in.seekg(0);
            std::string text;
            file::ReadRest(in, text);
            if (text.size() <= head.size())
                return {};
            json::Value doc;
            std::string error;
            if (json::Value::Parse(text, doc, error) && doc.IsObject())
                if (const json::Value* ns = doc.Find("namespace"); ns && ns->IsString())
                    return ns->string;
            return {};
        }

        std::string ElementName(const json::Value& element) {
            if (element.IsObject() && !element.object.empty())
                return SplitName(element.object[0].first);
            return {};
        }

        void ApplyModification(json::Value& def, const json::Value& mod) {
            const json::Value* arrayName = mod.Find("array_name");
            const json::Value* operation = mod.Find("operation");
            if (!arrayName || !operation || !arrayName->IsString() || !operation->IsString())
                return;
            json::Value* array = def.Find(arrayName->string);
            if (!array || !array->IsArray()) {
                const std::string op = operation->string;
                if (op != "insert_back" && op != "insert_front")
                    return;
                def.Set(arrayName->string, json::Value::MakeArray());
                array = def.Find(arrayName->string);
            }
            const std::string& op = operation->string;
            const json::Value* value = mod.Find("value");
            std::string target;
            if (const json::Value* n = mod.Find("control_name"))
                target = n->StringOr("");
            else if (const json::Value* n2 = mod.Find("binding_name"))
                target = n2->StringOr("");
            else if (const json::Value* n3 = mod.Find("name"))
                target = n3->StringOr("");
            const auto matches = [&](const json::Value& element) {
                if (arrayName->string == "bindings") {
                    const json::Value* b = element.Find("binding_name");
                    return b && b->StringOr("") == target;
                }
                return ElementName(element) == target;
            };
            const auto find = [&]() -> long {
                for (size_t i = 0; i < array->array.size(); i++)
                    if (matches(array->array[i]))
                        return static_cast<long>(i);
                return -1;
            };
            std::vector<json::Value> values;
            if (value) {
                if (value->IsArray())
                    values = value->array;
                else
                    values.push_back(*value);
            }
            if (op == "insert_back") {
                array->array.insert(array->array.end(), values.begin(), values.end());
            } else if (op == "insert_front") {
                array->array.insert(array->array.begin(), values.begin(), values.end());
            } else if (op == "insert_after" || op == "insert_before") {
                const long i = find();
                if (i < 0)
                    return;
                const long at = op == "insert_after" ? i + 1 : i;
                array->array.insert(array->array.begin() + at, values.begin(), values.end());
            } else if (op == "remove") {
                const long i = find();
                if (i >= 0)
                    array->array.erase(array->array.begin() + i);
            } else if (op == "replace") {
                const long i = find();
                if (i < 0)
                    return;
                array->array.erase(array->array.begin() + i);
                array->array.insert(array->array.begin() + i, values.begin(), values.end());
            } else if (op == "move_back" || op == "move_front" || op == "move_after" || op == "move_before") {
                const long i = find();
                if (i < 0)
                    return;
                json::Value moved = array->array[static_cast<size_t>(i)];
                array->array.erase(array->array.begin() + i);
                if (op == "move_back") {
                    array->array.push_back(std::move(moved));
                } else if (op == "move_front") {
                    array->array.insert(array->array.begin(), std::move(moved));
                } else {
                    std::string other;
                    if (const json::Value* t = mod.Find("target_control_name"))
                        other = t->StringOr("");
                    long j = -1;
                    for (size_t k = 0; k < array->array.size(); k++)
                        if (ElementName(array->array[k]) == other)
                            j = static_cast<long>(k);
                    if (j < 0) {
                        array->array.insert(array->array.begin() +
                                                std::min<long>(i, static_cast<long>(array->array.size())),
                                            std::move(moved));
                    } else {
                        array->array.insert(array->array.begin() + (op == "move_after" ? j + 1 : j),
                                            std::move(moved));
                    }
                }
            }
        }
    }

    uint64_t UiLibrary::Stamp(const std::string& path) {
        std::error_code ec;
        const auto time = fs::last_write_time(path, ec);
        if (ec)
            return 0;
        const uint64_t size = static_cast<uint64_t>(fs::file_size(path, ec));
        return static_cast<uint64_t>(time.time_since_epoch().count()) * 1315423911ull ^ size;
    }

    void UiLibrary::SetRoots(std::vector<std::string> r) {
        roots = std::move(r);
    }

    bool UiLibrary::Scan() {
        files.clear();
        namespaces.clear();
        documents.clear();
        globals.clear();
        globalsLoaded = false;
        globalsPath.clear();
        problems.clear();
        stamps.clear();
        watched.clear();

        std::unordered_map<std::string, std::string> fileNamespaces;
        for (size_t r = roots.size(); r-- > 0;) {
            const fs::path root(roots[r]);
            std::error_code ec;
            if (!fs::is_directory(root, ec))
                continue;
            watched.push_back(roots[r]);
            std::vector<std::pair<std::string, std::string>> found;
            for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec),
                 end;
                 !ec && it != end; it.increment(ec)) {
                if (!it->is_regular_file(ec) || it->path().extension() != ".json")
                    continue;
                found.emplace_back(fs::relative(it->path(), root, ec).generic_string(), it->path().string());
            }
            std::ranges::sort(found);
            for (auto& entry : found) {
                File file;
                file.rel = entry.first;
                file.path = entry.second;
                file.root = r;
                file.stamp = Stamp(file.path);
                stamps.emplace_back(file.path, file.stamp);
                if (file.rel == "_global_variables.json") {
                    globalsPath = file.path;
                    continue;
                }
                if (file.rel == "_ui_defs.json")
                    continue;
                file.ns = QuickNamespace(file.path);
                if (file.ns.empty()) {

                    const auto inherited = fileNamespaces.find(file.rel);
                    if (inherited == fileNamespaces.end())
                        continue;
                    file.ns = inherited->second;
                }
                fileNamespaces[file.rel] = file.ns;
                files.push_back(std::move(file));
            }
        }
        for (size_t i = 0; i < files.size(); i++)
            namespaces[files[i].ns].files.push_back(i);
        return !files.empty();
    }

    bool UiLibrary::Changed() const {
        for (const auto& s : stamps)
            if (Stamp(s.first) != s.second)
                return true;
        size_t count = 0;
        for (const std::string& root : watched) {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec),
                 end;
                 !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec) && it->path().extension() == ".json")
                    count++;
        }
        return count != stamps.size();
    }

    namespace {

        void ApplyFormatColors(const Vars& globals) {
            static const std::pair<const char*, char> kMaterials[] = {
                {"minecoin_gold", 'g'}, {"quartz", 'h'}, {"iron", 'i'},     {"netherite", 'j'},
                {"redstone", 'm'},      {"copper", 'n'}, {"gold", 'p'},     {"emerald", 'q'},
                {"diamond", 's'},       {"lapis", 't'},  {"amethyst", 'u'}, {"resin", 'v'}};
            const auto rgbOf = [](const json::Value& v, uint32_t& out) {
                if (!v.IsArray() || v.array.size() < 3)
                    return false;
                float c[3];
                bool bytes = false;
                for (int i = 0; i < 3; i++) {
                    if (!v.array[i].IsNumber())
                        return false;
                    c[i] = static_cast<float>(v.array[i].number);
                    bytes = bytes || c[i] > 1.0f;
                }
                out = 0;
                for (int i = 0; i < 3; i++) {
                    const float n = bytes ? c[i] : c[i] * 255.0f;
                    out = (out << 8) | static_cast<uint32_t>(std::clamp(std::lround(n), 0L, 255L));
                }
                return true;
            };
            std::vector<std::pair<char, uint32_t>> colors;
            uint32_t rgb = 0;
            for (const char* codes = "0123456789abcdefghijmnpqstuv"; *codes; codes++) {
                const auto it = globals.find(std::string("$") + *codes + "_color_format");
                if (it != globals.end() && rgbOf(it->second, rgb))
                    colors.emplace_back(*codes, rgb);
            }
            for (const auto& [name, code] : kMaterials) {
                const auto it = globals.find(std::string("$material_") + name + "_color");
                if (it != globals.end() && rgbOf(it->second, rgb))
                    colors.emplace_back(code, rgb);
            }
            SetFormatColorOverrides(colors);
        }
    }

    const Vars& UiLibrary::GlobalVariables() {
        if (!globalsLoaded) {
            globalsLoaded = true;
            for (size_t r = roots.size(); r-- > 0;) {
                const std::string path = (fs::path(roots[r]) / "_global_variables.json").string();
                std::string text;
                if (!file::Read(path, text))
                    continue;
                json::Value root;
                std::string error;
                if (!json::Value::Parse(text, root, error)) {
                    problems.push_back(path + ": " + error);
                    continue;
                }
                for (const auto& member : root.object)
                    if (!member.first.empty() && member.first[0] == '$') {
                        std::string name = member.first;
                        const size_t bar = name.find('|');
                        if (bar != std::string::npos)
                            name = name.substr(0, bar);
                        globals[name] = member.second;
                    }
            }
            if (!deferFormatColors)
                ApplyFormatColors(globals);
        }
        return globals;
    }

    void UiLibrary::PublishFormatColors() {
        // GlobalVariables has already been prepared on the worker.
        if (!globalsLoaded)
            GlobalVariables();
        deferFormatColors = false;
        ApplyFormatColors(globals);
    }

    void UiLibrary::LoadNamespace(const std::string& nsName, Namespace& ns) {
        ns.loaded = true;
        for (const size_t index : ns.files) {
            const File& file = files[index];
            std::string text;
            if (!file::Read(file.path, text))
                continue;
            json::Value root;
            std::string error;
            if (!json::Value::Parse(text, root, error)) {
                problems.push_back(file.rel + ": " + error);
                if (!root.IsObject())
                    continue;
            }
            documents.push_back(std::move(root));
            const json::Value& doc = documents.back();
            for (const auto& member : doc.object) {
                if (member.first == "namespace" || !member.second.IsObject())
                    continue;
                const std::string name = SplitName(member.first);
                // Native server factories may inherit the vanilla title definition.
                // Do not replace that template with the Java title on custom HUDs.
                if (preservePackHud && nsName == "hud" && file.rel == "_perlin_java.json" &&
                    name == "hud_title_text")
                    continue;

                if (name.contains('/')) {
                    const size_t slash = name.find('/');
                    auto& list = ns.nested[name.substr(0, slash)];
                    const std::string rest = name.substr(slash + 1);
                    auto existing = std::ranges::find_if(list, [&](const auto& e) {
                        return e.first == rest;
                    });
                    if (existing != list.end())
                        existing->second = &member.second;
                    else
                        list.emplace_back(rest, &member.second);
                    continue;
                }
                Def def;
                def.json = &member.second;
                def.key = member.first;
                def.ns = nsName;
                const json::Value* mods = member.second.Find("modifications");
                auto existing = ns.defs.find(name);
                if (mods && mods->IsArray() && existing != ns.defs.end()) {
                    json::Value patched = *existing->second.json;
                    for (const json::Value& mod : mods->array)
                        ApplyModification(patched, mod);
                    for (const auto& prop : member.second.object)
                        if (prop.first != "modifications" && prop.first != "controls")
                            patched.Set(prop.first, prop.second);
                    documents.push_back(std::move(patched));
                    def.json = &documents.back();
                    def.key = existing->second.key;
                } else if (existing != ns.defs.end() &&
                           (!member.first.contains('@') || member.first == existing->second.key)) {

                    json::Value merged = *existing->second.json;
                    for (const auto& prop : member.second.object)
                        merged.Set(prop.first, prop.second);
                    documents.push_back(std::move(merged));
                    def.json = &documents.back();
                    def.key = existing->second.key;
                }
                ns.defs[name] = def;
            }
        }
    }

    bool UiLibrary::DefinedBefore(const std::string& ns, size_t root) const {
        auto it = namespaces.find(ns);
        if (it == namespaces.end())
            return false;
        for (const size_t index : it->second.files)
            if (files[index].root < root)
                return true;
        return false;
    }

    const UiLibrary::Def* UiLibrary::Find(const std::string& ns, const std::string& name) {
        auto it = namespaces.find(ns);
        if (it == namespaces.end())
            return nullptr;
        if (!it->second.loaded)
            LoadNamespace(ns, it->second);
        auto def = it->second.defs.find(name);
        return def == it->second.defs.end() ? nullptr : &def->second;
    }

    const std::unordered_map<std::string, std::vector<std::pair<std::string, const json::Value*>>>*
    UiLibrary::Nested(const std::string& ns) {
        auto it = namespaces.find(ns);
        if (it == namespaces.end())
            return nullptr;
        if (!it->second.loaded)
            LoadNamespace(ns, it->second);
        return it->second.nested.empty() ? nullptr : &it->second.nested;
    }

}
