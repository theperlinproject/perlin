#include "util/PackPath.hpp"
#include "client/systems/resources/TexturePack.hpp"

#include "client/systems/resources/JavaPack.hpp"
#include "client/systems/resources/BetaTextures.hpp"
#include "client/systems/resources/PackRoots.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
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
#include "util/SystemInfo.hpp"

namespace perlin {
    namespace fs = std::filesystem;

    struct TexturePack::Impl {
        struct Archive {
            mz_zip_archive zip{};
            FILE* file = nullptr;
            bool open = false;
            Archive() = default;
            Archive(const Archive&) = delete;
            Archive& operator=(const Archive&) = delete;
            ~Archive() {
                if (open)
                    mz_zip_reader_end(&zip);
                if (file)
                    std::fclose(file);
            }
        };
        struct Layer {
            std::string runtimeOwner;
            runtime_assets::Files memory;
            bool beta = false;
            Texture betaTerrain, betaItems;
            bool java = false;

            bool legacyGui = false;
            std::string folder;
            std::unordered_map<std::string, std::string> folderIndex;
            // The layers of a pack read the same archive.
            std::shared_ptr<Archive> archive;
            std::unordered_map<std::string, mz_uint> index;
            std::string label;
            PackOptions options;
            // The Java sheet that pictures were cut from last, until other textures no longer need it.
            std::string sheetPath;
            Texture sheet;
            int loadsWithoutSheet = 0;
        };
        std::vector<std::unique_ptr<Layer>> layers;
        std::string serverOverlay;
        bool serverLoaded = false;
        bool betaEnabled = false;

        void AppendBeta() {
            auto layer = std::make_unique<Layer>();
            layer->label = "Beta 1.7.3";
            layer->beta = layer->java = true;
            layers.push_back(std::move(layer));
        }
        const PackChoices* choices = nullptr;
        mutable std::mutex mutex;

        void Reset() {
            layers.clear();
            betaEnabled = false;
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
            const size_t inside = paths::PackName(dir / "x").size() - 1;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec),
                 end;
                 !ec && it != end; it.increment(ec)) {
                std::error_code entryError;
                if (fs::is_regular_file(it->symlink_status(entryError)) && !entryError)
                    files.push_back(paths::PackName(it->path()).substr(inside));
            }
            std::ranges::sort(files);
            return files;
        }

        // The paths in an archive, and the number of the entry behind each.
        std::vector<std::string> ZipFiles(mz_zip_archive& zip, std::vector<mz_uint>& entries) {
            std::vector<std::string> files;
            const mz_uint count = mz_zip_reader_get_num_files(&zip);
            files.reserve(count);
            entries.reserve(count);
            std::string path;
            for (mz_uint i = 0; i < count; ++i) {
                if (!ZipFileName(zip, i, path) || mz_zip_reader_is_file_a_directory(&zip, i) ||
                    !packroots::Normalize(path))
                    continue;
                files.push_back(path);
                entries.push_back(i);
            }
            return files;
        }

    }

    bool TexturePack::SetBetaTextures(bool enabled) {
        std::lock_guard lock(impl->mutex);
        if (impl->betaEnabled == enabled)
            return false;
        if (enabled)
            impl->AppendBeta();
        else
            std::erase_if(impl->layers, [](const auto& layer) { return layer->beta; });
        impl->betaEnabled = enabled;
        ++generation;
        return true;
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

    void TexturePack::SetChoices(const PackChoices* choices) {
        std::lock_guard lock(impl->mutex);
        impl->choices = choices;
    }

    std::vector<PackOptions> TexturePack::Options() const {
        std::lock_guard lock(impl->mutex);
        std::vector<PackOptions> options;
        for (const auto& layer : impl->layers)
            if (!layer->options.id.empty())
                options.push_back(layer->options);
        return options;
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
        // The first file whose lower-case path starts with `wanted`, or is it.
        size_t FindFile(const std::vector<std::string>& files, const std::string& wanted, bool whole) {
            std::string lower;
            const auto found = std::ranges::find_if(files, [&](const std::string& path) {
                if (whole ? path.size() != wanted.size() : path.size() < wanted.size())
                    return false;
                packroots::LowerInto(lower, path);
                return lower.starts_with(wanted);
            });
            return static_cast<size_t>(found - files.begin());
        }

        PackOptions OptionsOf(TexturePack::Impl::Archive* archive, const fs::path& source,
                              const std::string& path, const std::vector<std::string>& files,
                              const std::vector<mz_uint>& entries, const std::string& name) {
            std::string text, error;
            if (!archive) {
                file::Read(source / paths::PackPath(path), text);
            } else if (const size_t at = FindFile(files, str::Lower(path), true); at != files.size()) {
                size_t size = 0;
                if (void* data = mz_zip_reader_extract_to_heap(&archive->zip, entries[at], &size, 0)) {
                    text.assign(static_cast<const char*>(data), size);
                    mz_free(data);
                }
            }
            json::Value manifest;
            json::Value::Parse(text, manifest, error);
            return ReadPackOptions(manifest, name);
        }

        bool OpenPackLayers(std::vector<std::unique_ptr<TexturePack::Impl::Layer>>& layers,
                            const fs::path& source, const std::string& name, const PackChoices* choices,
                            std::string& error) {
            using Layer = TexturePack::Impl::Layer;
            std::error_code ec;
            if (!fs::exists(source, ec)) {
                error = "no such texture pack: " + paths::PackName(source);
                return false;
            }
            const bool directory = fs::is_directory(source, ec);
            std::vector<std::string> files;
            std::vector<mz_uint> entries;
            std::shared_ptr<TexturePack::Impl::Archive> archive;
            if (directory) {
                files = FolderFiles(source);
            } else {
                archive = std::make_shared<TexturePack::Impl::Archive>();
                if (!OpenZipReader(archive->zip, source, archive->file,
                                   MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY)) {
                    error = "not a readable zip/mcpack archive: " + paths::PackName(source);
                    return false;
                }
                archive->open = true;
                files = ZipFiles(archive->zip, entries);
            }
            auto roots = packroots::Discover(files);
            if (roots.empty()) {
                error = "no supported resource-pack contents inside " + paths::PackName(source);
                return false;
            }
            PackOptions options;
            const std::string main = roots.front().prefix;
            if (!roots.front().java) {
                options = OptionsOf(archive.get(), source, main + "manifest.json", files, entries, name);
                const int chosen =
                    (choices ? *choices : PackChoices{}).ChosenSubpack(options, sysinfo::TotalMemory());
                if (chosen >= 0) {
                    // Spelled as in the files, which matters on case-sensitive systems.
                    const std::string wanted =
                        main + "subpacks/" + options.subpacks[static_cast<size_t>(chosen)].folder + "/";
                    if (const size_t inside = FindFile(files, str::Lower(wanted), false);
                        inside != files.size())
                        roots.insert(roots.begin(), {files[inside].substr(0, wanted.size()), false});
                }
            }
            std::vector<std::unique_ptr<Layer>> opened;
            for (const auto& root : roots) {
                auto layer = std::make_unique<Layer>();
                layer->label = name;
                layer->java = root.java;
                layer->archive = archive;
                if (!root.java && root.prefix == main)
                    layer->options = options;
                if (directory)
                    layer->folder = paths::PackName(source / paths::PackPath(root.prefix));
                const std::string prefix = str::Lower(root.prefix);
                std::string lower;
                for (size_t i = 0; i < files.size(); ++i) {
                    packroots::LowerInto(lower, files[i]);
                    if (!lower.starts_with(prefix))
                        continue;
                    std::string inside = lower.substr(prefix.size());
                    layer->legacyGui |= inside.starts_with("textures/gui/");
                    if (directory)
                        layer->folderIndex.emplace(std::move(inside), files[i].substr(prefix.size()));
                    else
                        layer->index.emplace(std::move(inside), entries[i]);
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
            return layer->runtimeOwner.empty();
        });
        error.clear();
        impl->serverLoaded = false;
        const auto mount = [&](const std::string& directory, const std::string& name,
                               const std::string& label, std::string& message) {
            return paths::TryPack(directory, name, message, [&](const fs::path& source) {
                return OpenPackLayers(impl->layers, source, label, impl->choices, message);
            });
        };
        if (!impl->serverOverlay.empty()) {
            std::string one;
            impl->serverLoaded = mount({}, impl->serverOverlay, "server", one);
            if (!impl->serverLoaded)
                error += one;
        }
        for (const std::string& name : names) {
            if (name.empty())
                continue;
            std::string one;
            if (!mount(packsDir, name, name, one))
                error += (error.empty() ? "" : "; ") + one;
        }
        if (impl->betaEnabled)
            impl->AppendBeta();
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
        return CommitRuntimeLocked(owner, std::move(files));
    }
    bool TexturePack::PatchRuntime(const std::string& owner, runtime_assets::Files writes,
                                   const std::vector<std::string>& removes) {
        if (owner.empty() || !runtime_assets::Valid(writes) || removes.size() > runtime_assets::MaxFiles)
            return false;
        std::lock_guard lock(impl->mutex);
        runtime_assets::Files merged;
        for (const auto& layer : impl->layers)
            if (layer->runtimeOwner == owner) {
                merged = layer->memory;
                break;
            }
        for (const auto& path : removes)
            if (writes.contains(path) || !merged.erase(path))
                return false;
        for (auto& [path, bytes] : writes)
            merged.insert_or_assign(path, std::move(bytes));
        if (!runtime_assets::Valid(merged))
            return false;
        return CommitRuntimeLocked(owner, std::move(merged));
    }
    bool TexturePack::ReadRuntime(const std::string& owner, const std::string& path, uint32_t offset,
                                  uint32_t limit, uint32_t& total, std::vector<uint8_t>& bytes) const {
        if (owner.empty() || !runtime_assets::Path(path) || !limit || limit > (1u << 20))
            return false;
        std::lock_guard lock(impl->mutex);
        for (const auto& layer : impl->layers) {
            if (layer->runtimeOwner != owner)
                continue;
            auto it = layer->memory.find(path);
            if (it == layer->memory.end() || offset > it->second.size())
                return false;
            total = static_cast<uint32_t>(it->second.size());
            auto begin = it->second.begin() + offset;
            bytes.assign(begin, begin + std::min(total - offset, limit));
            return true;
        }
        return false;
    }
    bool TexturePack::CommitRuntimeLocked(const std::string& owner, runtime_assets::Files files) {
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
            if (l->beta) {
                if (betaart::Find(rel).sheet)
                    return true;
                continue;
            }
            if (l->java || l->legacyGui)
                for (const javapack::Source& source : javapack::Sources(rel)) {
                    if (l->archive ? l->index.contains(str::Lower(source.path))
                                   : l->folderIndex.contains(str::Lower(source.path)))
                        return true;
                }
            if (l->archive) {
                if (l->index.contains(str::Lower(rel)))
                    return true;
                if (const size_t dot = rel.find_last_of('.');
                    dot != std::string::npos &&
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
            if (l->beta)
                return betaart::Load(rel, l->betaTerrain, l->betaItems, out);
            if (!l->runtimeOwner.empty()) {
                const auto it = l->memory.find(rel);
                return it != l->memory.end() &&
                       LoadTextureMemory(it->second.data(), it->second.size(), out) && out.width > 0 &&
                       out.height > 0;
            }
            {
                if (l->archive) {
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
                        void* setData =
                            mz_zip_reader_extract_to_heap(&l->archive->zip, setIt->second, &setSize, 0);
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
                            void* imageData = mz_zip_reader_extract_to_heap(&l->archive->zip, imageIt->second,
                                                                            &imageSize, 0);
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
                    void* data = mz_zip_reader_extract_to_heap(&l->archive->zip, it->second, &size, 0);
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
            if (l.archive) {
                const auto it = l.index.find(str::Lower(path));
                if (it == l.index.end())
                    return false;
                size_t size = 0;
                void* data = mz_zip_reader_extract_to_heap(&l.archive->zip, it->second, &size, 0);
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

        constexpr size_t kLargestKeptSheet = 16u << 20;
        constexpr int kLoadsUntilSheetGoes = 256;

        const Texture* JavaSheet(TexturePack::Impl::Layer& l, const std::string& path, Texture& scratch) {
            if (l.sheetPath != path) {
                if (!LoadJavaFile(l, path, scratch))
                    return nullptr;
                if (scratch.pixels.size() > kLargestKeptSheet)
                    return &scratch;
                l.sheet = std::move(scratch);
                l.sheetPath = path;
            }
            l.loadsWithoutSheet = 0;
            return &l.sheet;
        }

        void ReleaseUnusedSheet(TexturePack::Impl::Layer& l) {
            if (l.sheetPath.empty() || ++l.loadsWithoutSheet < kLoadsUntilSheetGoes)
                return;
            l.sheetPath.clear();
            l.sheet = {};
        }

        bool ReadLayerText(const TexturePack::Impl::Layer* l, const std::string& rel, std::string& out) {
            if (!l->runtimeOwner.empty()) {
                const auto it = l->memory.find(rel);
                if (it == l->memory.end())
                    return false;
                out.assign(it->second.begin(), it->second.end());
                return true;
            }
            if (l->archive) {
                const auto found = l->index.find(str::Lower(rel));
                if (found == l->index.end())
                    return false;
                size_t size = 0;
                void* data = mz_zip_reader_extract_to_heap(&l->archive->zip, found->second, &size, 0);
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
            std::ifstream in(paths::PackPath(l->folder) / paths::PackPath(found->second), std::ios::binary);
            if (!in)
                return false;
            file::ReadRest(in, out);
            return true;
        }

        bool LoadJava(TexturePack::Impl::Layer& l, const std::string& rel, Texture& out) {
            if (l.beta)
                return rel == "textures/blocks/grass_side_overlay.png" && LoadDirect(&l, rel, out);
            Texture scratch;
            if (javapack::Compose(
                    rel,
                    [&](const std::string& path, Texture& copy) {
                        const Texture* sheet = JavaSheet(l, path, scratch);
                        if (sheet)
                            copy = *sheet;
                        return sheet != nullptr;
                    },
                    out))
                return true;
            for (const javapack::Source& source : javapack::Sources(rel)) {
                if (source.Whole()) {
                    if (LoadJavaFile(l, source.path, scratch)) {
                        out = std::move(scratch);
                        if (std::string mcmeta; ReadLayerText(&l, source.path + ".mcmeta", mcmeta))
                            out.animation = ParseTextureAnimation(mcmeta, out.width, out.height);
                        return true;
                    }
                } else if (const Texture* sheet = JavaSheet(l, source.path, scratch);
                           sheet && javapack::Crop(*sheet, source, out)) {
                    return true;
                }
            }
            return false;
        }
    }

    bool TexturePack::Load(const std::string& rel, Texture& out) const {
        return LoadCandidates({rel}, out);
    }

    bool TexturePack::LoadCandidates(const std::vector<std::string>& paths, Texture& out,
                                     Match* match) const {
        std::lock_guard lock(impl->mutex);

        const auto finish = [&](const std::string& rel) {
            if (rel.contains("entity/steve") || rel.contains("entity/alex") || rel.contains("entity/player/"))
                UpgradeLegacySkinTexture(out);
            return true;
        };
        for (const auto& l : impl->layers)
            ReleaseUnusedSheet(*l);
        for (size_t i = 0; i < impl->layers.size(); ++i) {
            const auto& l = impl->layers[i];
            const auto fits = [&](const std::string& rel) {
                return !l->java || l->beta ||
                       javapack::FitEntity(
                           rel,
                           [&](const std::string& path, Texture& sheet) {
                               return LoadJavaFile(*l, path, sheet);
                           },
                           out);
            };
            for (const auto& rel : paths)
                if (LoadDirect(l.get(), rel, out) && fits(rel)) {
                    out.animation.reset();
                    if (std::string mcmeta; ReadLayerText(l.get(), rel + ".mcmeta", mcmeta))
                        out.animation = ParseTextureAnimation(mcmeta, out.width, out.height);
                    if (match)
                        *match = {i, rel, l->beta};
                    return finish(rel);
                }
            for (const auto& rel : paths)
                if ((l->java || l->legacyGui) && LoadJava(*l, rel, out)) {
                    if (match)
                        match->java = true;
                    return finish(rel);
                }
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
        return ReadLayerText(impl->layers[layer].get(), rel, out);
    }

    std::map<std::string, std::string>
    TexturePack::LayerTexts(size_t layer, const std::function<bool(std::string_view)>& wanted) const {
        std::vector<std::string> paths;
        {
            std::lock_guard lock(impl->mutex);
            if (layer >= impl->layers.size() || impl->layers[layer]->java)
                return {};
            const auto pick = [&](const auto& index) {
                for (const auto& entry : index)
                    if (wanted(entry.first))
                        paths.push_back(entry.first);
            };
            pick(impl->layers[layer]->index);
            pick(impl->layers[layer]->folderIndex);
        }
        std::map<std::string, std::string> texts;
        for (const std::string& path : paths)
            if (std::string text; LayerReadText(layer, path, text))
                texts.emplace(path, std::move(text));
        return texts;
    }

    bool TexturePack::LayerLoad(size_t layer, const std::string& rel, Texture& out) const {
        std::unique_lock lock(impl->mutex);
        if (layer >= impl->layers.size())
            return false;
        Impl::Layer* from = impl->layers[layer].get();
        if (from->beta || !from->runtimeOwner.empty() || !from->archive)
            return LoadDirect(from, rel, out);
        const auto it = from->index.find(str::Lower(rel));
        if (it == from->index.end())
            return LoadDirect(from, rel, out);
        size_t size = 0;
        const std::unique_ptr<void, decltype(&mz_free)> data(
            mz_zip_reader_extract_to_heap(&from->archive->zip, it->second, &size, 0), mz_free);
        // A large sky takes long to decode, and the render thread may need the pack meanwhile.
        lock.unlock();
        return data && LoadTextureMemory(static_cast<const unsigned char*>(data.get()), size, out) &&
               out.width > 0 && out.height > 0;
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
            if (l->archive) {
                const auto found = l->index.find(str::Lower(rel));
                if (found == l->index.end())
                    continue;
                size_t size = 0;
                void* data = mz_zip_reader_extract_to_heap(&l->archive->zip, found->second, &size, 0);
                if (!data)
                    continue;
                out.emplace_back(static_cast<const char*>(data), size);
                mz_free(data);
            } else if (!l->folder.empty()) {
                const auto found = l->folderIndex.find(str::Lower(rel));
                if (found == l->folderIndex.end())
                    continue;
                if (std::string text;
                    file::Read(paths::PackPath(l->folder) / paths::PackPath(found->second), text))
                    out.push_back(std::move(text));
            }
        }
        return out;
    }

    std::vector<std::string> TexturePack::ListFiles(const std::string& dirRel,
                                                    const std::string& suffix) const {
        return ListFiles(dirRel, suffix, false);
    }

    std::vector<std::string> TexturePack::ListFiles(const std::string& dirRel, const std::string& suffix,
                                                    bool recursive) const {
        std::lock_guard lock(impl->mutex);
        std::vector<std::string> out;
        std::string prefix = str::Lower(dirRel);
        if (!prefix.empty() && prefix.back() != '/')
            prefix += '/';
        const std::string lowerSuffix = str::Lower(suffix);
        const auto matches = [&](const std::string& lowerPath) {
            return lowerPath.starts_with(prefix) &&
                   (recursive || lowerPath.find('/', prefix.size()) == std::string::npos) &&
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
            if (l->archive) {
                for (const auto& [path, idx] : l->index)
                    if (matches(path)) {
                        std::string original;
                        if (recursive && ZipFileName(l->archive->zip, idx, original) &&
                            packroots::Normalize(original) && original.size() >= path.size())
                            out.push_back(original.substr(original.size() - path.size()));
                        else
                            out.push_back(path);
                    }
            } else if (recursive) {
                for (const auto& [path, original] : l->folderIndex)
                    if (matches(path))
                        out.push_back(original);
            } else if (!l->folder.empty()) {
                std::error_code ec;
                for (const auto& entry :
                     fs::directory_iterator(paths::PackPath(l->folder) / paths::PackPath(dirRel), ec))
                    if (entry.is_regular_file(ec)) {
                        const std::string rel =
                            (dirRel.empty() || dirRel.back() == '/' ? dirRel : dirRel + "/") +
                            paths::PackName(entry.path().filename());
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
            for (const auto& part : paths::PackPath(path))
                if (part == ".." || part == "." || part.empty())
                    return false;
            return true;
        }
        // Reject symlink components rather than resolving paths outside the mounted pack.
        bool AssetPath(const fs::path& root, const std::string& rel, fs::path& out) {
            out = root;
            std::error_code ec;
            for (const auto& part : paths::PackPath(rel)) {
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
            out.push_back({layer->label, layer->java, !layer->runtimeOwner.empty()});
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
        if (l->archive) {
            const auto it = l->index.find(str::Lower(path));
            if (it == l->index.end())
                return false;
            mz_zip_archive_file_stat st{};
            if (!mz_zip_reader_file_stat(&l->archive->zip, it->second, &st) || st.m_uncomp_size > limit ||
                st.m_is_directory)
                return false;
            out.resize(static_cast<size_t>(st.m_uncomp_size));
            uint8_t dummy = 0;
            return mz_zip_reader_extract_to_mem(&l->archive->zip, it->second,
                                                out.empty() ? &dummy : out.data(), out.size(), 0) != 0;
        }
        fs::path file;
        const auto found = l->folderIndex.find(str::Lower(path));
        if (l->folder.empty() || found == l->folderIndex.end() ||
            !AssetPath(paths::PackPath(l->folder), found->second, file))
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
        } else if (l->archive) {
            for (const auto& [path, index] : l->index)
                if (!add(path))
                    return false;
        } else {
            fs::path folder;
            if (l->folder.empty() || !AssetPath(paths::PackPath(l->folder), directory, folder))
                return false;
            std::error_code ec;
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->symlink_status(ec).type() != fs::file_type::regular)
                    continue;
                if (!add((directory.empty() ? "" : directory + "/") + paths::PackName(it->path().filename())))
                    return false;
            }
            if (ec)
                return false;
        }
        std::ranges::sort(out);
        return true;
    }

}
