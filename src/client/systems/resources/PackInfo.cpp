#include "client/systems/resources/PackInfo.hpp"
#include "client/systems/resources/ProgrammerArt.hpp"

#include "util/JsonValue.hpp"

#include "util/ZipFile.hpp"
#include "util/Strings.hpp"
#include "util/FileIo.hpp"

#include <miniz.h>
#include <stb_image.h>
#include <cmath>
#include <sstream>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace perlin {
    namespace fs = std::filesystem;

    namespace {

        void StripBom(std::string& text) {
            if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
                static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
                text.erase(0, 3);
        }

        struct Source {
            bool zip = false;
            fs::path folder;
            mz_zip_archive archive{};
            FILE* file = nullptr;
            bool open = false;
            std::string prefix;

            ~Source() {
                if (open)
                    mz_zip_reader_end(&archive);
                if (file)
                    std::fclose(file);
            }

            bool Read(const std::string& rel, std::string& out, size_t limit = 1024 * 1024,
                      bool text = true) {
                if (!zip) {
                    const fs::path path = folder / rel;
                    std::error_code ec;
                    if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
                        return false;
                    const auto length = fs::file_size(path, ec);
                    if (ec || length > limit)
                        return false;
                    std::ifstream in(path, std::ios::binary);
                    if (!in)
                        return false;
                    out.resize(static_cast<size_t>(length) + 1);
                    in.read(out.data(), static_cast<std::streamsize>(out.size()));
                    out.resize(static_cast<size_t>(in.gcount()));
                    if (in.bad() || out.size() != length)
                        return false;
                    if (text)
                        StripBom(out);
                    return true;
                }
                const int index = mz_zip_reader_locate_file(&archive, (prefix + rel).c_str(), nullptr, 0);
                mz_zip_archive_file_stat st{};
                if (index < 0 || !mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &st) ||
                    st.m_uncomp_size > limit)
                    return false;
                size_t size = 0;
                void* data = mz_zip_reader_extract_to_heap(&archive, static_cast<mz_uint>(index), &size, 0);
                if (!data)
                    return false;
                out.assign(static_cast<const char*>(data), size);
                mz_free(data);
                if (text)
                    StripBom(out);
                return true;
            }
        };

        void Flatten(const json::Value& node, std::string& out, const std::string& inheritedCode) {
            static const std::pair<const char*, char> kColors[] = {
                {"black", '0'},     {"dark_blue", '1'},    {"dark_green", '2'}, {"dark_aqua", '3'},
                {"dark_red", '4'},  {"dark_purple", '5'},  {"gold", '6'},       {"gray", '7'},
                {"dark_gray", '8'}, {"blue", '9'},         {"green", 'a'},      {"aqua", 'b'},
                {"red", 'c'},       {"light_purple", 'd'}, {"yellow", 'e'},     {"white", 'f'}};
            if (node.IsString()) {
                out += node.string;
                return;
            }
            if (node.IsArray()) {
                for (const json::Value& item : node.array)
                    Flatten(item, out, inheritedCode);
                return;
            }
            if (!node.IsObject())
                return;
            std::string code = inheritedCode;
            if (const json::Value* color = node.Find("color"))
                for (const auto& [name, letter] : kColors)
                    if (color->StringOr("") == name)
                        code = std::string("\xC2\xA7") + letter;
            std::string styles;
            for (const auto& [key, letter] :
                 {std::pair<const char*, char>{"bold", 'l'}, {"italic", 'o'}, {"obfuscated", 'k'}})
                if (const json::Value* flag = node.Find(key);
                    flag && flag->type == json::Value::Type::Bool && flag->boolean)
                    styles += std::string("\xC2\xA7") + letter;
            const bool formatted = !code.empty() || !styles.empty();
            if (formatted)
                out += code + styles;
            if (const json::Value* text = node.Find("text"))
                out += text->StringOr("");
            if (const json::Value* extra = node.Find("extra"))
                Flatten(*extra, out, code);
            if (formatted)
                out += "\xC2\xA7r";
        }

        std::string TrimExt(std::string name) {
            const size_t dot = name.rfind('.');
            return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
        }
    }

    PackMeta ReadPackMeta(const fs::path& p, const std::string& language) {
        PackMeta meta;
        const auto filename = p.filename().u8string();
        const std::string rawName(filename.begin(), filename.end());
        meta.name = rawName;
        Source src;
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            src.folder = p;
            // Packs can have a single wrapper folder. Never follow a marker
            // containing an absolute path from another machine or a stale mount.
            if (!fs::is_regular_file(p / "manifest.json", ec)) {
                ec.clear();
                fs::path found;
                for (fs::directory_iterator i(p, ec), end; !ec && i != end; i.increment(ec)) {
                    std::error_code childEc;
                    if (fs::is_directory(i->symlink_status(childEc)) && !childEc &&
                        fs::is_regular_file(i->path() / "manifest.json", childEc) && !childEc) {
                        if (!found.empty()) {
                            found.clear();
                            break;
                        }
                        found = i->path();
                    }
                }
                if (!found.empty())
                    src.folder = found;
            }
        } else {
            if (!OpenZipReader(src.archive, p, src.file))
                return meta;
            src.zip = true;
            src.open = true;
            const mz_uint count = mz_zip_reader_get_num_files(&src.archive);
            size_t bestDepth = std::string::npos;
            for (mz_uint i = 0; i < count; i++) {
                mz_zip_archive_file_stat st;
                if (!mz_zip_reader_file_stat(&src.archive, i, &st))
                    continue;
                std::string file = st.m_filename;
                std::replace(file.begin(), file.end(), '\\', '/');
                const std::string lower = str::Lower(file);
                for (const char* marker : {"manifest.json", "pack.mcmeta", "pack.json"}) {
                    const std::string m = marker;
                    if (lower.size() < m.size() || lower.compare(lower.size() - m.size(), m.size(), m) != 0)
                        continue;
                    if (lower.size() > m.size() && lower[lower.size() - m.size() - 1] != '/')
                        continue;
                    const size_t depth = static_cast<size_t>(std::ranges::count(lower, '/'));
                    if (depth < bestDepth && depth <= 2) {
                        bestDepth = depth;
                        src.prefix = file.substr(0, file.size() - m.size());
                    }
                }
            }
        }
        std::string text;
        if (src.Read("manifest.json", text)) {
            json::Value json;
            std::string error;
            if (json::Value::Parse(text, json, error))
                if (const json::Value* header = json.Find("header"); header && header->IsObject()) {
                    meta.hasManifest = true;
                    if (const json::Value* u = header->Find("uuid"))
                        meta.uuid = u->StringOr("");
                    if (const json::Value* n = header->Find("name"))
                        meta.name = n->StringOr(meta.name);
                    if (const json::Value* d = header->Find("description"))
                        meta.description = d->StringOr("");
                    if (const json::Value* v = header->Find("version")) {
                        if (v->IsString())
                            meta.version = v->string;
                        else if (v->IsArray()) {
                            for (const auto& part : v->array) {
                                const double value = part.NumberOr(-1);
                                if (!std::isfinite(value) || value < 0 || value > 2147483647 ||
                                    std::floor(value) != value) {
                                    meta.version.clear();
                                    break;
                                }
                                meta.version += (meta.version.empty() ? "" : ".") +
                                                std::to_string(static_cast<int>(value));
                            }
                        }
                    }
                }
        } else if (src.Read("pack.json", text)) {
            json::Value json;
            std::string error;
            if (json::Value::Parse(text, json, error)) {
                if (const json::Value* n = json.Find("name"))
                    meta.name = n->StringOr(meta.name);
                if (const json::Value* d = json.Find("description"))
                    meta.description = d->StringOr("");
            }
        } else if (src.Read("pack.mcmeta", text)) {
            json::Value json;
            std::string error;
            if (json::Value::Parse(text, json, error))
                if (const json::Value* pack = json.Find("pack"))
                    if (const json::Value* d = pack->Find("description"))
                        Flatten(*d, meta.description, "");
        }
        // Resolve manifest translation keys in the pack itself, not the active
        // global language table (another pack may use the same keys).
        if (meta.hasManifest) {
            const auto resolve = [&](const std::string& lang) {
                if (lang.empty() || lang.find_first_not_of(
                                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
                                        std::string::npos)
                    return;
                std::string data;
                if (!src.Read("texts/" + lang + ".lang", data))
                    return;
                std::istringstream lines(data);
                for (std::string line; std::getline(lines, line);) {
                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();
                    const size_t eq = line.find('=');
                    if (eq == std::string::npos || line.starts_with('#'))
                        continue;
                    const auto key = line.substr(0, eq);
                    auto value = line.substr(eq + 1);
                    if (const auto comment = value.find("\t#"); comment != std::string::npos)
                        value.resize(comment);
                    if (key == meta.name && !value.empty())
                        meta.name = value;
                    if (key == meta.description && !value.empty())
                        meta.description = value;
                }
            };
            resolve(language);
            if (language != "en_US")
                resolve("en_US");
        }
        if (meta.name.empty() || meta.name == "pack.name")
            meta.name = TrimExt(rawName);
        if (rawName == programmerart::kFileName) {
            meta.name = programmerart::kName;
            meta.description = programmerart::kDescription;
        }
        for (const char* icon : {"pack_icon.png", "pack.png", "icon.png"}) {
            std::string bytes;
            int w = 0, h = 0, channels = 0;
            if (src.Read(icon, bytes, 8 * 1024 * 1024, false) &&
                stbi_info_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                      static_cast<int>(bytes.size()), &w, &h, &channels) &&
                w > 0 && h > 0 && w <= 2048 && h <= 2048 &&
                LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(),
                                  meta.icon)) {
                meta.hasIcon = true;
                break;
            }
        }
        return meta;
    }
}
