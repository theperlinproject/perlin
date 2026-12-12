#include "client/systems/resources/TexturePack.hpp"

#include "client/systems/resources/JavaPack.hpp"
#include "client/systems/resources/PackRoots.hpp"
#include "util/ZipFile.hpp"
#include "util/Strings.hpp"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <unordered_map>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

namespace perlin {
    namespace fs = std::filesystem;

    struct TexturePack::Impl {
        struct Layer {
            std::string runtimeOwner;
            runtime_assets::Files memory;
            bool zipMode = false;
            bool java = false;

            bool legacyGui = false;
            std::string folder;
            std::unordered_map<std::string, std::string> folderIndex;
            mz_zip_archive zip{};
            FILE* zipFile = nullptr;
            bool zipOpen = false;
            std::unordered_map<std::string, mz_uint> index;
            std::string label;
            bool Active() const {
                return zipMode ? zipOpen : !folder.empty();
            }
            ~Layer() {
                Reset();
            }
            void Reset() {
                if (zipOpen)
                    mz_zip_reader_end(&zip);
                if (zipFile)
                    std::fclose(zipFile);
                zipFile = nullptr;
                zip = {};
                zipOpen = false;
                zipMode = false;
                java = false;
                legacyGui = false;
                folder.clear();
                folderIndex.clear();
                index.clear();
                label.clear();
            }
        };
        std::vector<std::unique_ptr<Layer>> layers;
        std::string serverOverlay;
        bool serverLoaded = false;
        mutable std::mutex mutex;

        void Reset() {
            for (auto& l : layers)
                l->Reset();
            layers.clear();
            serverLoaded = false;
        }
    };

    TexturePack::TexturePack() : impl(std::make_unique<Impl>()) {}
    TexturePack::~TexturePack() {
        impl->Reset();
    }

    TexturePack& TexturePack::Instance() {
        static TexturePack pack;
        return pack;
    }

    namespace {

        std::vector<std::string> FolderFiles(const fs::path& dir) {
            std::vector<std::string> files;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec),
                 end;
                 !ec && it != end; it.increment(ec)) {
                std::error_code entryError;
                if (fs::is_regular_file(it->symlink_status(entryError)) && !entryError)
                    files.push_back(it->path().lexically_relative(dir).generic_string());
            }
            std::ranges::sort(files);
            return files;
        }

        using ArchiveEntries = std::vector<std::pair<std::string, mz_uint>>;
        ArchiveEntries ZipEntries(mz_zip_archive& zip) {
            ArchiveEntries entries;
            const mz_uint count = mz_zip_reader_get_num_files(&zip);
            entries.reserve(count);
            for (mz_uint i = 0; i < count; ++i) {
                mz_zip_archive_file_stat st{};
                if (!mz_zip_reader_file_stat(&zip, i, &st) || mz_zip_reader_is_file_a_directory(&zip, i))
                    continue;
                auto path = packroots::Normalize(st.m_filename);
                if (!path.empty())
                    entries.emplace_back(std::move(path), i);
            }
            return entries;
        }

    }

    void TexturePack::Close() {
        std::lock_guard lock(impl->mutex);
        impl->Reset();
        ++generation;
    }

    void TexturePack::SetServerOverlay(std::string path) {
        std::lock_guard lock(impl->mutex);
        impl->serverOverlay = std::move(path);
        impl->serverLoaded = false;
    }

    bool TexturePack::ServerOverlayLoaded() const {
        std::lock_guard lock(impl->mutex);
        return impl->serverLoaded;
    }

    bool TexturePack::Active() const {
        std::lock_guard lock(impl->mutex);
        return !impl->layers.empty();
    }

    std::string TexturePack::Description() const {
        std::lock_guard lock(impl->mutex);
        std::string out;
        std::string previous;
        for (const auto& l : impl->layers) {
            if (l->label != previous)
                out += (out.empty() ? "" : ", ") + l->label;
            previous = l->label;
        }
        return out;
    }

    namespace {
        bool OpenPackLayers(std::vector<std::unique_ptr<TexturePack::Impl::Layer>>& layers,
                            const fs::path& source, const std::string& name, std::string& error) {
            using Layer = TexturePack::Impl::Layer;
            std::error_code ec;
            if (!fs::exists(source, ec)) {
                error = "no such texture pack: " + source.generic_string();
                return false;
            }
            const bool directory = fs::is_directory(source, ec);
            std::vector<std::string> files;
            ArchiveEntries entries;
            auto first = std::make_unique<Layer>();
            if (directory) {
                files = FolderFiles(source);
            } else {
                if (!OpenZipReader(first->zip, source, first->zipFile)) {
                    error = "not a readable zip/mcpack archive: " + source.generic_string();
                    return false;
                }
                first->zipOpen = first->zipMode = true;
                entries = ZipEntries(first->zip);
                files.reserve(entries.size());
                for (const auto& [path, index] : entries)
                    files.push_back(path);
            }
            const auto roots = packroots::Discover(files);
            if (roots.empty()) {
                error = "no supported resource-pack contents inside " + source.generic_string();
                return false;
            }
            std::vector<std::unique_ptr<Layer>> opened;
            for (const auto& root : roots) {
                auto layer = first ? std::move(first) : std::make_unique<Layer>();
                layer->label = name;
                layer->java = root.java;
                if (directory) {
                    layer->folder = (source / root.prefix).generic_string();
                    const std::string prefix = str::Lower(root.prefix);
                    for (const auto& path : files) {
                        const auto lower = str::Lower(path);
                        if (lower.starts_with(prefix))
                            layer->folderIndex.emplace(lower.substr(prefix.size()),
                                                       path.substr(prefix.size()));
                    }
                    layer->legacyGui = std::ranges::any_of(layer->folderIndex, [](const auto& entry) {
                        return entry.first.starts_with("textures/gui/");
                    });
                } else {
                    if (!layer->zipOpen) {
                        if (!OpenZipReader(layer->zip, source, layer->zipFile)) {
                            error = "could not open supplementary pack layer: " + source.generic_string();
                            return false;
                        }
                        layer->zipOpen = layer->zipMode = true;
                        entries = ZipEntries(layer->zip);
                    }
                    const std::string prefix = str::Lower(root.prefix);
                    for (const auto& [path, index] : entries) {
                        const std::string lower = str::Lower(path);
                        if (lower.starts_with(prefix))
                            layer->index.emplace(lower.substr(prefix.size()), index);
                    }
                    layer->legacyGui = std::ranges::any_of(layer->index, [](const auto& entry) {
                        return entry.first.starts_with("textures/gui/");
                    });
                }
                Log("textures", "opened {} layer '{}' ({})", name, root.prefix,
                    directory ? files.size() : layer->index.size());
                opened.push_back(std::move(layer));
            }
            for (auto& layer : opened)
                layers.push_back(std::move(layer));
            return true;
        }

    }

    bool TexturePack::OpenStack(const std::string& packsDir, const std::vector<std::string>& names,
                                std::string& error) {
        std::lock_guard lock(impl->mutex);
        generation++;
        // Runtime layers are highest priority and remain mounted across user pack reloads.
        std::erase_if(impl->layers, [](const auto& layer) {
            if (!layer->runtimeOwner.empty())
                return false;
            layer->Reset();
            return true;
        });
        error.clear();
        impl->serverLoaded = false;
        if (!impl->serverOverlay.empty()) {
            std::string one;
            impl->serverLoaded = OpenPackLayers(impl->layers, fs::path(impl->serverOverlay), "server", one);
            if (!impl->serverLoaded)
                error += one;
        }
        for (const std::string& name : names) {
            if (name.empty())
                continue;
            std::string one;
            if (!OpenPackLayers(impl->layers, fs::path(packsDir) / name, name, one))
                error += (error.empty() ? "" : "; ") + one;
        }
        return !impl->layers.empty();
    }

    bool TexturePack::Open(const std::string& packsDir, const std::string& name, std::string& error) {
        return OpenStack(packsDir, name.empty() ? std::vector<std::string>{} : std::vector<std::string>{name},
                         error);
    }

    bool TexturePack::ReplaceRuntime(const std::string& owner, runtime_assets::Files files) {
        if (owner.empty() || !runtime_assets::Valid(files))
            return false;
        std::lock_guard lock(impl->mutex);
        size_t total = runtime_assets::Bytes(files), count = 0;
        for (const auto& layer : impl->layers)
            if (!layer->runtimeOwner.empty() && layer->runtimeOwner != owner) {
                total += runtime_assets::Bytes(layer->memory);
                ++count;
            }
        if (total > runtime_assets::MaxTotal || (!files.empty() && count >= 32))
            return false;
        auto it = std::ranges::find_if(impl->layers, [&](const auto& l) {
            return l->runtimeOwner == owner;
        });
        if (files.empty()) {
            if (it != impl->layers.end()) {
                impl->layers.erase(it);
                ++generation;
            }
            return true;
        }
        if (it != impl->layers.end()) {
            (*it)->memory = std::move(files);
        } else {
            auto layer = std::make_unique<Impl::Layer>();
            layer->runtimeOwner = owner;
            layer->label = "runtime:" + owner;
            layer->memory = std::move(files);
            // Earlier lexicographical owner wins, independent of load order.
            const auto pos = std::ranges::find_if(impl->layers, [&](const auto& l) {
                return l->runtimeOwner.empty() || l->runtimeOwner > owner;
            });
            impl->layers.insert(pos, std::move(layer));
        }
        ++generation;
        return true;
    }
    bool TexturePack::RemoveRuntime(const std::string& owner) {
        std::lock_guard lock(impl->mutex);
        if (owner.empty())
            return false;
        if (!std::erase_if(impl->layers, [&](const auto& l) {
                return l->runtimeOwner == owner;
            }))
            return false;
        ++generation;
        return true;
    }
    std::vector<std::string> TexturePack::RuntimeFiles(const std::string& owner) const {
        std::lock_guard lock(impl->mutex);
        std::vector<std::string> out;
        for (const auto& l : impl->layers)
            if (l->runtimeOwner == owner && !owner.empty())
                for (const auto& [path, _] : l->memory)
                    out.push_back(path);
        return out;
    }
    bool TexturePack::Has(const std::string& rel) const {
        std::lock_guard lock(impl->mutex);
        for (const auto& l : impl->layers) {
            if (!l->runtimeOwner.empty()) {
                if (l->memory.contains(rel))
                    return true;
                continue;
            }
            if (l->java || l->legacyGui)
                for (const javapack::Source& source : javapack::Sources(rel)) {
                    if (l->zipMode ? (l->zipOpen && l->index.contains(str::Lower(source.path)))
                                   : l->folderIndex.contains(str::Lower(source.path)))
                        return true;
                }
            if (l->zipMode) {
                if (l->zipOpen && l->index.contains(str::Lower(rel)))
                    return true;
                if (const size_t dot = rel.find_last_of('.');
                    l->zipOpen && dot != std::string::npos &&
                    l->index.contains(str::Lower(rel.substr(0, dot) + ".texture_set.json")))
                    return true;
            } else if (!l->folder.empty()) {
                if (l->folderIndex.contains(str::Lower(rel)))
                    return true;
                if (const size_t dot = rel.find_last_of('.');
                    dot != std::string::npos &&
                    l->folderIndex.contains(str::Lower(rel.substr(0, dot) + ".texture_set.json")))
                    return true;
            }
        }
        return false;
    }

    namespace {
        bool LoadDirect(TexturePack::Impl::Layer* l, const std::string& rel, Texture& out) {
            if (!l->runtimeOwner.empty()) {
                const auto it = l->memory.find(rel);
                return it != l->memory.end() &&
                       LoadTextureMemory(it->second.data(), it->second.size(), out) && out.width > 0 &&
                       out.height > 0;
            }
            {
                if (l->zipMode) {
                    if (!l->zipOpen)
                        return false;
                    const auto it = l->index.find(str::Lower(rel));
                    if (it == l->index.end()) {
                        const size_t dot = rel.find_last_of('.');
                        if (dot == std::string::npos)
                            return false;
                        const std::string base = rel.substr(0, dot);
                        const auto setIt = l->index.find(str::Lower(base + ".texture_set.json"));
                        if (setIt == l->index.end())
                            return false;
                        size_t setSize = 0;
                        void* setData = mz_zip_reader_extract_to_heap(&l->zip, setIt->second, &setSize, 0);
                        if (!setData)
                            return false;
                        std::string image;
                        unsigned char rgba[4] = {255, 255, 255, 255};
                        const bool parsed = TextureSetColor(
                            std::string(static_cast<const char*>(setData), setSize), image, rgba);
                        mz_free(setData);
                        if (!parsed)
                            return false;
                        if (image.empty()) {
                            MakeFlatTexture(rgba, 16, out);
                            return true;
                        }
                        const size_t slash = rel.find_last_of('/');
                        const std::string dir =
                            slash == std::string::npos ? std::string() : rel.substr(0, slash + 1);
                        for (const char* extension : {".png", ".tga"}) {
                            const auto imageIt = l->index.find(str::Lower(dir + image + extension));
                            if (imageIt == l->index.end())
                                continue;
                            size_t imageSize = 0;
                            void* imageData =
                                mz_zip_reader_extract_to_heap(&l->zip, imageIt->second, &imageSize, 0);
                            if (!imageData)
                                continue;
                            const bool loaded = LoadTextureMemory(
                                static_cast<const unsigned char*>(imageData), imageSize, out);
                            mz_free(imageData);
                            if (loaded && out.width > 0 && out.height > 0)
                                return true;
                        }
                        return false;
                    }
                    size_t size = 0;
                    void* data = mz_zip_reader_extract_to_heap(&l->zip, it->second, &size, 0);
                    if (!data)
                        return false;
                    const bool ok = LoadTextureMemory(static_cast<const unsigned char*>(data), size, out);
                    mz_free(data);
                    if (ok && out.width > 0 && out.height > 0)
                        return true;
                } else if (!l->folder.empty()) {
                    const auto it = l->folderIndex.find(str::Lower(rel));
                    if (it != l->folderIndex.end() && LoadTexture(l->folder + "/" + it->second, out) &&
                        out.width > 0 && out.height > 0)
                        return true;
                    // Preserve Bedrock texture-set fallback for directory packs.
                    if (it == l->folderIndex.end() && LoadTexture(l->folder + "/" + rel, out) &&
                        out.width > 0 && out.height > 0)
                        return true;
                }
            }
            return false;
        }

        bool LoadJavaFile(TexturePack::Impl::Layer& l, const std::string& path, Texture& out) {
            if (l.zipMode) {
                if (!l.zipOpen)
                    return false;
                const auto it = l.index.find(str::Lower(path));
                if (it == l.index.end())
                    return false;
                size_t size = 0;
                void* data = mz_zip_reader_extract_to_heap(&l.zip, it->second, &size, 0);
                if (!data)
                    return false;
                const bool ok = LoadTextureMemory(static_cast<const unsigned char*>(data), size, out);
                mz_free(data);
                return ok && out.width > 0 && out.height > 0;
            }
            const auto it = l.folderIndex.find(str::Lower(path));
            return it != l.folderIndex.end() && LoadTexture(l.folder + "/" + it->second, out) &&
                   out.width > 0 && out.height > 0;
        }

        bool LoadJava(TexturePack::Impl::Layer& l, const std::string& rel, Texture& out) {
            if (javapack::Compose(
                    rel,
                    [&](const std::string& path, Texture& sheet) {
                        return LoadJavaFile(l, path, sheet);
                    },
                    out))
                return true;
            for (const javapack::Source& source : javapack::Sources(rel)) {
                Texture sheet;
                if (LoadJavaFile(l, source.path, sheet) && javapack::Crop(sheet, source, out))
                    return true;
            }
            return false;
        }
    }

    bool TexturePack::Load(const std::string& rel, Texture& out) const {
        return LoadCandidates({rel}, out);
    }

    bool TexturePack::LoadCandidates(const std::vector<std::string>& paths, Texture& out) const {
        std::lock_guard lock(impl->mutex);

        const auto finish = [&](const std::string& rel) {
            if (rel.contains("entity/steve") || rel.contains("entity/alex") || rel.contains("entity/player/"))
                UpgradeLegacySkinTexture(out);
            return true;
        };
        for (const auto& l : impl->layers) {
            for (const auto& rel : paths)
                if (LoadDirect(l.get(), rel, out))
                    return finish(rel);
            for (const auto& rel : paths)
                if ((l->java || l->legacyGui) && LoadJava(*l, rel, out))
                    return finish(rel);
        }
        return false;
    }

    javapack::GrassLayers TexturePack::LoadJavaGrassLayers(const std::vector<std::string>& sidePaths) const {
        std::lock_guard lock(impl->mutex);
        return javapack::ResolveGrassLayers(
            impl->layers.size(),
            [&](size_t i) {
                return impl->layers[i]->java;
            },
            [&](size_t i) {
                const auto& layer = impl->layers[i];
                Texture base;
                return std::ranges::any_of(sidePaths,
                                           [&](const auto& path) {
                                               return LoadDirect(layer.get(), path, base);
                                           }) ||
                       ((layer->java || layer->legacyGui) &&
                        std::ranges::any_of(sidePaths, [&](const auto& path) {
                            return LoadJava(*layer, path, base);
                        }));
            },
            [&](size_t i, Texture& overlay) {
                return LoadJava(*impl->layers[i], "textures/blocks/grass_side_overlay.png", overlay);
            });
    }

    size_t TexturePack::LayerCount() const {
        std::lock_guard lock(impl->mutex);
        return impl->layers.size();
    }

    bool TexturePack::LayerJava(size_t layer) const {
        std::lock_guard lock(impl->mutex);
        return layer < impl->layers.size() && impl->layers[layer]->java;
    }

    bool TexturePack::LayerReadText(size_t layer, const std::string& rel, std::string& out) const {
        std::lock_guard lock(impl->mutex);
        if (layer >= impl->layers.size())
            return false;
        const auto& l = impl->layers[layer];
        if (!l->runtimeOwner.empty()) {
            const auto it = l->memory.find(rel);
            if (it == l->memory.end())
                return false;
            out.assign(it->second.begin(), it->second.end());
            return true;
        }
        if (l->zipMode) {
            if (!l->zipOpen)
                return false;
            const auto found = l->index.find(str::Lower(rel));
            if (found == l->index.end())
                return false;
            size_t size = 0;
            void* data = mz_zip_reader_extract_to_heap(&l->zip, found->second, &size, 0);
            if (!data)
                return false;
            out.assign(static_cast<const char*>(data), size);
            mz_free(data);
            return true;
        }
        if (l->folder.empty())
            return false;
        const auto found = l->folderIndex.find(str::Lower(rel));
        if (found == l->folderIndex.end())
            return false;
        std::ifstream in(fs::path(l->folder) / found->second, std::ios::binary);
        if (!in)
            return false;
        file::ReadRest(in, out);
        return true;
    }

    bool TexturePack::LayerLoad(size_t layer, const std::string& rel, Texture& out) const {
        std::lock_guard lock(impl->mutex);
        return layer < impl->layers.size() && LoadDirect(impl->layers[layer].get(), rel, out);
    }

    std::vector<std::string> TexturePack::ReadTextLayers(const std::string& rel) const {
        std::lock_guard lock(impl->mutex);
        std::vector<std::string> out;
        for (auto it = impl->layers.rbegin(); it != impl->layers.rend(); ++it) {
            const auto& l = *it;
            if (!l->runtimeOwner.empty()) {
                const auto found = l->memory.find(rel);
                if (found != l->memory.end())
                    out.emplace_back(found->second.begin(), found->second.end());
                continue;
            }
            if (l->zipMode) {
                if (!l->zipOpen)
                    continue;
                const auto found = l->index.find(str::Lower(rel));
                if (found == l->index.end())
                    continue;
                size_t size = 0;
                void* data = mz_zip_reader_extract_to_heap(&l->zip, found->second, &size, 0);
                if (!data)
                    continue;
                out.emplace_back(static_cast<const char*>(data), size);
                mz_free(data);
            } else if (!l->folder.empty()) {
                const auto found = l->folderIndex.find(str::Lower(rel));
                if (found == l->folderIndex.end())
                    continue;
                std::ifstream in(fs::path(l->folder) / found->second, std::ios::binary);
                if (!in)
                    continue;
                out.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
        }
        return out;
    }

    std::vector<std::string> TexturePack::ListFiles(const std::string& dirRel,
                                                    const std::string& suffix) const {
        std::lock_guard lock(impl->mutex);
        std::vector<std::string> out;
        std::string prefix = str::Lower(dirRel);
        if (!prefix.empty() && prefix.back() != '/')
            prefix += '/';
        const std::string lowerSuffix = str::Lower(suffix);
        const auto matches = [&](const std::string& lowerPath) {
            return lowerPath.starts_with(prefix) && lowerPath.find('/', prefix.size()) == std::string::npos &&
                   lowerPath.size() >= lowerSuffix.size() &&
                   lowerPath.compare(lowerPath.size() - lowerSuffix.size(), lowerSuffix.size(),
                                     lowerSuffix) == 0;
        };
        for (auto it = impl->layers.rbegin(); it != impl->layers.rend(); ++it) {
            const auto& l = *it;
            if (!l->runtimeOwner.empty()) {
                for (const auto& [path, _] : l->memory)
                    if (matches(str::Lower(path)))
                        out.push_back(path);
                continue;
            }
            if (l->zipMode) {
                for (const auto& [path, idx] : l->index)
                    if (matches(path))
                        out.push_back(path);
            } else if (!l->folder.empty()) {
                std::error_code ec;
                for (const auto& entry : fs::directory_iterator(fs::path(l->folder) / dirRel, ec))
                    if (entry.is_regular_file(ec)) {
                        const std::string rel =
                            (dirRel.empty() || dirRel.back() == '/' ? dirRel : dirRel + "/") +
                            entry.path().filename().string();
                        if (matches(str::Lower(rel)))
                            out.push_back(rel);
                    }
            }
        }
        return out;
    }
    namespace {
        bool AssetRelative(const std::string& path, bool allowEmpty) {
            if (path.empty())
                return allowEmpty;
            if (path.size() > 240 || path.find_first_of("\\:") != std::string::npos ||
                path.find('\0') != std::string::npos || path.front() == '/')
                return false;
            for (const auto& part : fs::path(path))
                if (part == ".." || part == "." || part.empty())
                    return false;
            return true;
        }
        // Reject symlink components rather than resolving paths outside the mounted pack.
        bool AssetPath(const fs::path& root, const std::string& rel, fs::path& out) {
            out = root;
            std::error_code ec;
            for (const auto& part : fs::path(rel)) {
                if (part.empty())
                    continue;
                out /= part;
                const auto status = fs::symlink_status(out, ec);
                if (ec || fs::is_symlink(status))
                    return false;
            }
            const auto canonicalRoot = fs::canonical(root, ec);
            if (ec)
                return false;
            const auto canonicalFile = fs::canonical(out, ec);
            if (ec)
                return false;
            auto mismatch = std::mismatch(canonicalRoot.begin(), canonicalRoot.end(), canonicalFile.begin(),
                                          canonicalFile.end());
            return mismatch.first == canonicalRoot.end();
        }
    }
    std::pair<uint64_t, std::vector<TexturePack::AssetLayer>> TexturePack::AssetLayers() const {
        std::lock_guard lock(impl->mutex);
        std::vector<AssetLayer> out;
        for (const auto& layer : impl->layers)
            out.push_back({layer->label, layer->java});
        return {generation.load(), std::move(out)};
    }
    bool TexturePack::AssetRead(uint64_t version, uint32_t layer, const std::string& path,
                                std::vector<uint8_t>& out, size_t limit) const {
        if (!AssetRelative(path, false))
            return false;
        std::lock_guard lock(impl->mutex);
        if (version != generation.load() || layer >= impl->layers.size())
            return false;
        const auto& l = impl->layers[layer];
        if (!l->runtimeOwner.empty()) {
            const auto it = l->memory.find(path);
            if (it == l->memory.end() || it->second.size() > limit)
                return false;
            out = it->second;
            return true;
        }
        if (l->zipMode) {
            if (!l->zipOpen)
                return false;
            const auto it = l->index.find(str::Lower(path));
            if (it == l->index.end())
                return false;
            mz_zip_archive_file_stat st{};
            if (!mz_zip_reader_file_stat(&l->zip, it->second, &st) || st.m_uncomp_size > limit ||
                st.m_is_directory)
                return false;
            out.resize(static_cast<size_t>(st.m_uncomp_size));
            uint8_t dummy = 0;
            return mz_zip_reader_extract_to_mem(&l->zip, it->second, out.empty() ? &dummy : out.data(),
                                                out.size(), 0) != 0;
        }
        fs::path file;
        const auto found = l->folderIndex.find(str::Lower(path));
        if (l->folder.empty() || found == l->folderIndex.end() || !AssetPath(l->folder, found->second, file))
            return false;
        std::error_code ec;
        if (!fs::is_regular_file(file, ec) || ec)
            return false;
        const auto size = fs::file_size(file, ec);
        if (ec || size > limit)
            return false;
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return false;
        out.resize(static_cast<size_t>(size));
        return out.empty() ||
               bool(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size())));
    }
    bool TexturePack::AssetFiles(uint64_t version, uint32_t layer, const std::string& directory,
                                 const std::string& suffix, std::vector<std::string>& out) const {
        if (!AssetRelative(directory, true) || suffix.size() > 64 ||
            suffix.find_first_of("/\\:") != std::string::npos || suffix.find('\0') != std::string::npos)
            return false;
        std::lock_guard lock(impl->mutex);
        if (version != generation.load() || layer >= impl->layers.size())
            return false;
        const auto& l = impl->layers[layer];
        std::string prefix = str::Lower(directory);
        if (!prefix.empty())
            prefix += '/';
        const auto lowerSuffix = str::Lower(suffix);
        const auto add = [&](const std::string& path) {
            const auto lower = str::Lower(path);
            if (!AssetRelative(path, false) || !lower.starts_with(prefix) || !lower.ends_with(lowerSuffix) ||
                lower.find('/', prefix.size()) != std::string::npos)
                return true;
            if (out.size() == 4096)
                return false;
            out.push_back(path);
            return true;
        };
        if (!l->runtimeOwner.empty()) {
            for (const auto& [path, _] : l->memory)
                if (!add(path))
                    return false;
        } else if (l->zipMode) {
            for (const auto& [path, index] : l->index)
                if (!add(path))
                    return false;
        } else {
            fs::path folder;
            if (l->folder.empty() || !AssetPath(l->folder, directory, folder))
                return false;
            std::error_code ec;
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->symlink_status(ec).type() != fs::file_type::regular)
                    continue;
                if (!add((directory.empty() ? "" : directory + "/") + it->path().filename().string()))
                    return false;
            }
            if (ec)
                return false;
        }
        std::ranges::sort(out);
        return true;
    }

}
