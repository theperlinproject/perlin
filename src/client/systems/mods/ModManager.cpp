#include "client/systems/mods/ModInternal.hpp"
#include "client/systems/mods/ModTargets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <utility>
#include "util/Log.hpp"
#include "util/RemoveEntry.hpp"
#include "util/FileIo.hpp"
#include "util/ZipFile.hpp"

namespace perlin::mods {
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    using support::kPermissionNames;
    using support::PermissionName;
    using support::EmbeddedManifest;
    using support::ReadFile;
    using support::SafeRelative;

    namespace {
        constexpr std::chrono::minutes kLongestCompile{2};

        struct FoundMod {
            std::string name, archive;
            fs::path wasm, root, manifest, source;
            ManifestFile manifestFile;
            fs::file_time_type stamp = fs::file_time_type::min();
            uintmax_t size = 0;
        };

        bool IsArchive(const fs::path& p) {
            std::string ext = p.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
                return std::tolower(c);
            });
            return ext == ".zip" || ext == ".perlinmod";
        }

        ManifestFile ReadManifestFile(const fs::path& path, const ManifestFile* known) {
            std::error_code ec;
            ManifestFile out;
            out.path = path;
            out.size = fs::file_size(path, ec);
            out.stamp = fs::last_write_time(path, ec);
            // Some file systems count in steps of two seconds.
            out.settled = !ec && fs::file_time_type::clock::now() - out.stamp > std::chrono::seconds(2);
            if (known && known->Is(out)) {
                out.mains = known->mains;
                return out;
            }
            std::ifstream in(path, std::ios::binary);
            std::string text;
            file::ReadRest(in, text);
            json::Value doc;
            std::string error;
            if (json::Value::Parse(text, doc, error) && doc.IsObject())
                for (const char* key : {"main", "entry", "wasm"})
                    if (const json::Value* v = doc.Find(key); v && v->IsString())
                        if (fs::path rel; SafeRelative(v->StringOrEmpty(), rel))
                            out.mains.push_back(std::move(rel));
            return out;
        }

        bool ResolveModFolder(fs::path dir, const ManifestFile* known, FoundMod& out) {
            std::error_code ec;
            for (int depth = 0; depth < 3; depth++) {
                std::vector<fs::path> wasms, scripts, subdirs;
                bool manifestHere = false;
                for (const auto& e : fs::directory_iterator(dir, ec)) {
                    const std::string fn = e.path().filename().string();
                    if (fn.starts_with(".") || fn == "__MACOSX")
                        continue;
                    if (e.is_directory(ec))
                        subdirs.push_back(e.path());
                    else if (e.path().extension() == ".wasm")
                        wasms.push_back(e.path());
                    else if (IsLuau(e.path()))
                        scripts.push_back(e.path());
                    else if (fn == "manifest.json" || fn == "mod.json")
                        manifestHere = true;
                }
                if (wasms.empty() && scripts.empty() && !manifestHere && subdirs.size() == 1) {
                    dir = subdirs.front();
                    continue;
                }
                std::sort(wasms.begin(), wasms.end());
                fs::path manifest;
                for (const char* candidate : {"manifest.json", "mod.json"})
                    if (fs::is_regular_file(dir / candidate, ec)) {
                        manifest = dir / candidate;
                        break;
                    }
                fs::path wasm;
                if (!manifest.empty()) {
                    out.manifestFile = ReadManifestFile(manifest, known);
                    for (const fs::path& main : out.manifestFile.mains)
                        if (fs::is_regular_file(dir / main, ec)) {
                            wasm = dir / main;
                            break;
                        }
                }
                if (wasm.empty() && !wasms.empty())
                    wasm = wasms.front();
                if (wasm.empty() && !scripts.empty()) {
                    std::sort(scripts.begin(), scripts.end());
                    wasm = scripts.front();
                    for (const auto& script : scripts)
                        if (script.stem() == "main") {
                            wasm = script;
                            break;
                        }
                }
                if (wasm.empty())
                    return false;
                if (manifest.empty() && fs::is_regular_file(fs::path(wasm).replace_extension(".json"), ec)) {
                    manifest = fs::path(wasm).replace_extension(".json");
                    out.manifestFile = ReadManifestFile(manifest, known);
                }
                out.root = dir;
                out.wasm = wasm;
                out.manifest = manifest;
                out.size = fs::file_size(wasm, ec);
                out.stamp = fs::last_write_time(wasm, ec);
                if (!manifest.empty() && !IsLuau(wasm))
                    out.stamp = std::max(out.stamp, out.manifestFile.stamp);
                return true;
            }
            return false;
        }

        bool UnpackModArchive(const fs::path& archive, const fs::path& dest, const std::string& known,
                              std::string& signature) {
            std::error_code ec;
            const auto stamp = fs::last_write_time(archive, ec);
            const uintmax_t size = fs::file_size(archive, ec);
            signature = std::to_string(static_cast<long long>(stamp.time_since_epoch().count())) + ":" +
                        std::to_string(size);
            if (known == signature && fs::is_regular_file(dest / ".source", ec))
                return true;
            {
                std::ifstream in(dest / ".source", std::ios::binary);
                std::string have;
                file::ReadRest(in, have);
                if (have == signature)
                    return true;
            }
            fs::remove_all(dest, ec);
            fs::create_directories(dest, ec);
            mz_zip_archive zip{};
            FILE* handle = nullptr;
            if (!OpenZipReader(zip, archive, handle)) {
                Log("mods", "{}: not a readable zip", archive.filename().string());
                return false;
            }
            bool ok = true;
            const mz_uint count = mz_zip_reader_get_num_files(&zip);
            for (mz_uint i = 0; i < count && ok; i++) {
                mz_zip_archive_file_stat st;
                if (!mz_zip_reader_file_stat(&zip, i, &st) || mz_zip_reader_is_file_a_directory(&zip, i))
                    continue;
                fs::path rel;
                if (!SafeRelative(st.m_filename, rel))
                    continue;
                const fs::path target = dest / rel;
                fs::create_directories(target.parent_path(), ec);
                ok = mz_zip_reader_extract_to_file(&zip, i, target.string().c_str(), 0) != 0;
            }
            mz_zip_reader_end(&zip);
            if (handle)
                std::fclose(handle);
            if (!ok) {
                Log("mods", "{}: could not unpack", archive.filename().string());
                return false;
            }
            std::ofstream(dest / ".source", std::ios::binary) << signature;
            return true;
        }

        void MoveLooseWasm(const fs::path& directory, const fs::path& wasm) {
            std::error_code ec;
            const std::string stem = wasm.stem().string();
            const fs::path folder = directory / stem;
            if (fs::exists(folder, ec))
                return;
            fs::create_directories(folder, ec);
            if (ec)
                return;
            for (const char* ext : {".wasm", ".json", ".png"}) {
                const fs::path from = directory / (stem + ext);
                if (!fs::is_regular_file(from, ec))
                    continue;
                const fs::path to =
                    folder / (std::string(ext) == ".json" ? std::string("manifest.json") : stem + ext);
                fs::rename(from, to, ec);
            }
            Log("mods", "moved {} into its own folder, mods/{}/", wasm.filename().string(), stem);
        }
    }

    ModManager& ModManager::Instance() {
        static ModManager* instance = new ModManager();
        return *instance;
    }

    ModManager::ModManager() = default;

    ModManager::~ModManager() {
        Stop();
    }

    void ModManager::SetImageLoader(ImageLoader loader, ScopeId scope) {
        std::lock_guard lock(mutex);
        imageLoader = std::move(loader);
        imageLoaderScope = scope;
    }

    void ModManager::SetEnvironment(const std::string& version, const std::string& platformName) {
        std::lock_guard lock(mutex);
        gameVersion = version;
        platform = platformName;
    }

    ScopeId ModManager::OpenScope() {
        std::lock_guard lock(mutex);
        const ScopeId id = nextScope++;
        liveScopes.insert(id);
        return id;
    }

    void ModManager::CloseScope(ScopeId scope) {
        if (scope == 0)
            return;
        {
            std::unique_lock lock(opsMutex);
            std::erase_if(ops, [scope](const auto& entry) {
                return entry.second.scope == scope;
            });
        }
        std::vector<MainTask> dropped;
        ImageLoader droppedLoader;
        {
            std::lock_guard lock(mutex);
            liveScopes.erase(scope);
            cleanupHooks.erase(scope);
            std::erase_if(mainQueue, [&](MainTask& t) {
                if (t.scope != scope)
                    return false;
                dropped.push_back(std::move(t));
                return true;
            });
            if (imageLoaderScope == scope) {
                droppedLoader = std::move(imageLoader);
                imageLoader = nullptr;
                imageLoaderScope = 0;
            }
        }
    }

    void ModManager::SetCleanup(ScopeId scope, std::function<void(const std::string&)> callback) {
        std::lock_guard lock(mutex);
        if (liveScopes.contains(scope))
            cleanupHooks[scope] = std::move(callback);
    }
    void ModManager::NotifyCleanup(const std::string& plugin) {
        std::vector<std::function<void(const std::string&)>> callbacks;
        {
            std::lock_guard lock(mutex);
            for (const auto& [_, cb] : cleanupHooks)
                callbacks.push_back(cb);
        }
        for (const auto& cb : callbacks)
            cb(plugin);
    }

    void ModManager::SetDisabled(const std::vector<std::string>& names) {
        std::lock_guard lock(mutex);
        disabled = names;
        lastScan = {};
    }

    void ModManager::ApplyApproval(Plugin& mod) {
        const auto granted = approved.find(mod.name);
        const uint32_t allowed = granted == approved.end() ? 0u : granted->second;
        mod.needsApproval = (mod.requested & ~allowed) != 0;
        mod.permissions = mod.safePermissions | (allowed & mod.requested);
        mod.meta.requested = mod.requested;
        mod.meta.needsApproval = mod.needsApproval;
    }

    uint32_t ModManager::DangerousMask() {
        uint32_t mask = 0;
        for (const PermissionName& p : kPermissionNames)
            mask |= static_cast<uint32_t>(p.bit);
        return mask;
    }

    void ModManager::SetApproved(const std::vector<std::string>& entries) {
        std::lock_guard lock(mutex);
        approved.clear();
        for (const std::string& e : entries) {
            const size_t eq = e.rfind('=');
            if (eq == std::string::npos)
                continue;
            approved[e.substr(0, eq)] = static_cast<uint32_t>(std::strtoul(e.c_str() + eq + 1, nullptr, 10));
        }
        lastScan = {};
    }

    void ModManager::ReloadAll() {
        std::lock_guard lock(mutex);
        reloadAll = true;
        lastScan = {};
    }

    void ModManager::ReloadMod(const std::string& name) {
        std::lock_guard lock(mutex);
        if (std::ranges::find(reloadNames, name) == reloadNames.end())
            reloadNames.push_back(name);
        lastScan = {};
    }

    bool ModManager::RemoveMod(const std::string& name, std::string& error) {
        Plugin* mod = running && !tlsPlugin ? Find(name) : nullptr;
        if (!mod || mod->source.empty()) {
            error = "This mod is no longer there.";
            return false;
        }
        const fs::path source = mod->source;
        Unload(*mod);
        {
            std::lock_guard lock(mutex);
            lastScan = {};
        }
        if (!paths::RemoveEntry(source, error)) {
            Log("mods", "{} could not be deleted: {}", name, error);
            return false;
        }
        std::error_code ec;
        if (IsLuau(source))
            for (const char* ext : {".json", ".png"})
                fs::remove(fs::path(source).replace_extension(ext), ec);
        else
            fs::remove_all(fs::path(directory) / ".unpacked" / name, ec);
        Log("mods", "deleted {}", name);
        return true;
    }

    void ModManager::Start(const std::string& dir) {
        RegisterCore();
        directory = dir;
        std::error_code ec;
        fs::create_directories(directory, ec);
        running = true;
        lastScan = {};
    }

    void ModManager::Stop() {
        if (running && !mods.empty())
            Dispatch(abi::Event::ClientStopping, 500.0);
        if (!running.exchange(false) && mods.empty())
            return;
        std::vector<std::unique_ptr<Plugin>> taken;
        {
            std::lock_guard lock(mutex);
            taken.swap(mods);
            ++gfxLayerRevision;
            ++gfxTextureRevision;
        }
        for (auto& mod : taken)
            Unload(*mod);
        for (auto& mod : taken)
            if (mod->stuck)
                graveyard.push_back(std::move(mod));
        layerVersion++;
    }

    bool ModManager::HasPlugins() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        for (const auto& mod : mods)
            if (mod->loaded)
                return true;
        return false;
    }

    bool ModManager::HasPermission(const std::string& plugin, abi::Permission p) const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        for (const auto& mod : mods)
            if (mod->name == plugin)
                return (mod->permissions & static_cast<uint32_t>(p)) != 0;
        return false;
    }

    ModManager::Plugin* ModManager::Find(const std::string& name) const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        for (const auto& mod : mods)
            if (mod->name == name)
                return mod.get();
        return nullptr;
    }

    std::vector<ModInfo> ModManager::List() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        std::vector<ModInfo> out;
        for (const auto& mod : mods) {
            ModInfo info = mod->meta;
            info.name = mod->name;
            info.enabled = mod->enabled;
            info.loads = mod->loads;
            info.error = mod->error;
            info.lastEventId = mod->lastEventId.load(std::memory_order_relaxed);
            info.lastEventMs = mod->lastEventMs.load();
            info.observedEvents = mod->observedEvents.load(std::memory_order_relaxed);
            info.averageEventMs = info.observedEvents
                                      ? mod->observedEventNanos.load(std::memory_order_relaxed) /
                                            (1000000.0 * info.observedEvents)
                                      : 0.0;
            info.peakEventMs = mod->observedPeakNanos.load(std::memory_order_relaxed) / 1000000.0;
            info.arch = mod->arch;
            info.apiRevision = mod->apiRevision;
            info.hasSettings = mod->loaded && !mod->settings.empty();
            if (!mod->runtimeIcon.empty())
                info.iconPath = mod->runtimeIcon;
            info.state = mod->needsApproval                        ? "approval"
                         : !mod->enabled                           ? "disabled"
                         : mod->stuck                              ? "unresponsive"
                         : !mod->error.empty()                     ? "error"
                         : !info.clientTarget && info.serverTarget ? "singleplayer"
                         : !info.clientTarget                      ? "unsupported target"
                         : mod->loaded                             ? "running"
                                                                   : "loading";
            info.hooks.clear();
            if (mod->loaded) {
                const Subscriptions subs = mod->subs.Load();
                for (uint32_t id = 1; id < abi::kEventCount; id++)
                    if (Subscribed(subs, id) && id != static_cast<uint32_t>(abi::Event::HttpResponse))
                        if (const auto n = abi::SnakeName(static_cast<abi::Event>(id)); !n.empty())
                            info.hooks.emplace_back(n);
            }
            out.push_back(std::move(info));
        }
        std::ranges::sort(out, [](const ModInfo& a, const ModInfo& b) {
            return a.name < b.name;
        });
        return out;
    }

    std::vector<PluginCommand> ModManager::Commands() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        std::vector<PluginCommand> out;
        for (const auto& mod : mods)
            if (mod->loaded)
                out.insert(out.end(), mod->reg.commands.begin(), mod->reg.commands.end());
        return out;
    }

    std::vector<PluginKey> ModManager::Keys() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        std::vector<PluginKey> out;
        for (const auto& mod : mods)
            if (mod->loaded)
                out.insert(out.end(), mod->reg.keys.begin(), mod->reg.keys.end());
        return out;
    }

    std::vector<UiLayer> ModManager::Layers() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        std::vector<UiLayer> out;
        for (const auto& mod : mods)
            if (mod->loaded)
                for (const auto& entry : mod->reg.layers)
                    out.push_back(entry.second);
        std::ranges::stable_sort(out, [](const UiLayer& a, const UiLayer& b) {
            return a.z < b.z;
        });
        return out;
    }

    std::vector<GfxTexture> ModManager::GfxTextures() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        std::vector<GfxTexture> out;
        for (const auto& mod : mods)
            if (mod->loaded && !mod->revoked)
                for (auto& entry : mod->reg.textures) {
                    Plugin::Registrations::Tex& t = entry.second;
                    GfxTexture g{mod->name, entry.first, t.w, t.h, t.linear, t.version, t.rgba};
                    g.rectFrom = t.rectFrom;
                    g.rx0 = t.rx0;
                    g.ry0 = t.ry0;
                    g.rx1 = t.rx1;
                    g.ry1 = t.ry1;
                    out.push_back(std::move(g));
                    t.rectFrom = t.version;
                    t.rx0 = t.ry0 = t.rx1 = t.ry1 = 0;
                }
        return out;
    }

    std::vector<std::string> ModManager::GrabbingPlugins() const {
        std::lock_guard lock(const_cast<std::mutex&>(mutex));
        std::vector<std::string> out;
        for (const auto& mod : mods)
            if (mod->loaded && !mod->revoked && !mod->stuck && mod->reg.grab.load())
                out.push_back(mod->name);
        return out;
    }

    void ModManager::ReleaseGrabs() {
        std::lock_guard lock(mutex);
        for (const auto& mod : mods)
            mod->reg.grab = 0;
        RefreshGrabs();
    }

    void ModManager::ClearRegistrations(Plugin& mod) {
        mod.reg.services.clear();
        mod.ResetProfile();
        mod.reg.commands.clear();
        mod.reg.keys.clear();
        mod.reg.layers.clear();
        mod.reg.gfxLayers.clear();
        ++gfxLayerRevision;
        ++gfxTextureRevision;
        mod.reg.textures.clear();
        mod.reg.textureBytes = 0;
        mod.reg.gfxAccepted = mod.reg.gfxUnchanged = 0;
        mod.reg.grab = 0;
        RefreshGrabs();
        mod.settings.clear();
        mod.runtimeIcon.clear();
    }

    void ModManager::Unload(Plugin& mod) {
        if (mod.loaded && !mod.stuck) {
            bool c = false;
            Call(mod, abi::Event::Unload, abi::Writer{}, 500.0, c);
        }
        SaveSettings(mod);
        mod.loaded = false;
        if (std::exchange(mod.loadingSince, {})) {
            std::lock_guard gateLock(mod.gate);
            mod.Interrupt();
        }
        if (mod.thread.joinable()) {
            if (mod.stuck) {
                std::unique_lock lock(mod.job.mutex);
                if (mod.job.finished.wait_for(lock, std::chrono::milliseconds(500), [&] {
                        return mod.job.done;
                    })) {
                    mod.job.kind = Plugin::Job::Kind::Quit;
                    lock.unlock();
                    mod.job.wake.notify_all();
                    mod.thread.join();
                } else {
                    lock.unlock();
                    mod.thread.detach();
                }
            } else {
                {
                    std::lock_guard lock(mod.job.mutex);
                    mod.job.kind = Plugin::Job::Kind::Quit;
                }
                mod.job.wake.notify_all();
                mod.thread.join();
            }
        }
        {
            std::lock_guard lock(mutex);
            ClearRegistrations(mod);
        }
        NotifyCleanup(mod.name);
        layerVersion++;
        commandVersion++;
    }

    std::string ModManager::FindIcon(const Plugin& mod) const {
        const fs::path base = fs::path(mod.path).replace_extension("");
        const fs::path root = mod.root.empty() ? fs::path(directory) : fs::path(mod.root);
        std::vector<fs::path> candidates;
        fs::path rel;
        if (!mod.manifestIcon.empty() && SafeRelative(mod.manifestIcon, rel))
            candidates.push_back(root / rel);
        candidates.push_back(base.string() + ".png");
        candidates.push_back(root / "pack_icon.png");
        candidates.push_back(root / "icon.png");
        candidates.push_back(fs::path(directory) / (mod.name + ".data") / "pack_icon.png");
        candidates.push_back(fs::path(directory) / (mod.name + ".data") / "icon.png");
        std::error_code ec;
        for (const fs::path& c : candidates)
            if (fs::is_regular_file(c, ec))
                return c.string();
        return {};
    }

    void ModManager::ReadMeta(Plugin& mod) {
        ModInfo meta;
        meta.path = mod.path;
        meta.source = mod.source;
        meta.size = mod.size;
        meta.displayName = mod.name;
        uint32_t permissions = static_cast<uint32_t>(abi::Permission::Storage);
        const fs::path base = fs::path(mod.path).replace_extension("");
        std::string manifestIcon;
        std::vector<abi::SettingDef> manifestSettings;
        std::string manifestText;
        {
            std::ifstream in(mod.manifest.empty() ? base.string() + ".json" : mod.manifest, std::ios::binary);
            if (in)
                file::ReadRest(in, manifestText);
            else
                manifestText = EmbeddedManifest(mod.path);
        }
        PluginDescriptor descriptor;
        descriptor.id = mod.name;
        if (!manifestText.empty()) {
            const std::string& text = manifestText;
            json::Value json;
            std::string error;
            if (json::Value::Parse(text, json, error) && json.IsObject()) {
                const auto targets = ParseModTargets(json);
                meta.clientTarget = targets.client;
                meta.serverTarget = targets.server;
                const auto get = [&](const char* key) {
                    const json::Value* v = json.Find(key);
                    return v ? v->StringOr("") : std::string();
                };
                if (!get("name").empty())
                    meta.displayName = get("name");
                meta.description = get("description");
                meta.version = get("version");
                descriptor.version = meta.version;
                if (const auto* deps = json.Find("dependencies")) {
                    if (!deps->IsObject())
                        descriptor.error = "invalid dependencies";
                    for (const auto& [id, version] : deps->ObjectOrEmpty())
                        descriptor.dependencies.push_back({id, version.StringOr("")});
                }
                meta.author = get("author");
                meta.website = get("website");
                meta.updateUrl = get("update_url");
                if (const json::Value* upd = json.Find("update"); upd && upd->IsObject()) {
                    if (const json::Value* u = upd->Find("url"); u && !u->StringOr("").empty())
                        meta.updateUrl = u->StringOr("");
                    if (const json::Value* a = upd->Find("asset"))
                        meta.updateAsset = a->StringOr("");
                }
                if (const json::Value* v = json.Find("priority"))
                    meta.priority = static_cast<int>(std::clamp(v->NumberOr(0), -1000.0, 1000.0));
                if (const json::Value* v = json.Find("frame_rate"))
                    meta.frameRate = std::clamp(v->NumberOr(0), 0.0, 1000.0);
                manifestIcon = get("icon");
                if (const json::Value* list = json.Find("settings"); list && list->IsArray())
                    ParseManifestSettings(*list, manifestSettings);
                if (const json::Value* list = json.Find("permissions"); list && list->IsArray())
                    for (const json::Value& item : list->ArrayOrEmpty()) {
                        const std::string p = item.StringOr("");
                        for (const PermissionName& known : kPermissionNames)
                            if (p == known.name)
                                permissions |= static_cast<uint32_t>(known.bit);
                    }
            }
        }
        for (const PermissionName& known : kPermissionNames)
            if (permissions & static_cast<uint32_t>(known.bit))
                meta.permissions.push_back(known.name);
        meta.permissions.push_back("storage");
        mod.manifestIcon = std::move(manifestIcon);
        meta.iconPath = FindIcon(mod);
        std::lock_guard lock(mutex);
        mod.descriptor = std::move(descriptor);
        mod.manifestText = std::move(manifestText);
        mod.settings = std::move(manifestSettings);
        mod.requested = permissions & DangerousMask();
        mod.safePermissions = permissions & ~DangerousMask();
        mod.meta = std::move(meta);
        ApplyApproval(mod);
    }

    void ModManager::Load(Plugin& mod) {
        mod.error.clear();
        mod.revoked = false;
        mod.stuck = false;
        mod.lastEventId = static_cast<uint32_t>(abi::Event::Load);
        mod.asyncFrames = false;
        mod.lastWasTask = false;
        mod.frameDtAccum = 0;
        mod.lastFrameAt = {};
        mod.predictedCostNs = 50000;
        mod.job.snapshot.reset();
        mod.job.tasks.clear();
        ReadMeta(mod);
        mod.storage = (fs::path(directory) / (mod.name + ".data")).string();
        LoadKeys(mod);
        LoadSettings(mod);
        ApplySavedSettings(mod);
        if (IsLuau(mod.path) && mod.size > (2u << 20)) {
            std::lock_guard lock(mutex);
            mod.error = "Luau source exceeds 2 MiB";
            return;
        }
        if (!ReadFile(mod.path, mod.wasm)) {
            std::lock_guard lock(mutex);
            mod.error = "cannot read file";
            // An editor may still be writing it. The next scan tries again.
            mod.stamp = fs::file_time_type::min();
            return;
        }
        mod.subs.Store(AllEvents());
        Spawn(mod);
        {
            std::lock_guard lock(mod.job.mutex);
            mod.job.done = mod.job.prepared = mod.job.attended = false;
            mod.job.kind = Plugin::Job::Kind::Load;
        }
        mod.job.wake.notify_all();
        mod.loadingSince = Clock::now();
        FinishLoad(mod, std::chrono::milliseconds(200));
    }

    // Compiling a module can take seconds. The game goes on meanwhile and a later scan comes back.
    void ModManager::FinishLoad(Plugin& mod, std::chrono::milliseconds patience) {
        std::unique_lock lock(mod.job.mutex);
        if (!mod.job.finished.wait_for(lock, patience, [&] {
                return mod.job.prepared || mod.job.done;
            })) {
            if (Clock::now() - *mod.loadingSince < kLongestCompile)
                return;
            lock.unlock();
            mod.loadingSince.reset();
            Revoke(mod, "unresponsive: the plugin did not start");
            return;
        }
        mod.loadingSince.reset();
        mod.job.attended = true;
        mod.job.wake.notify_all();
        const bool finished = mod.job.finished.wait_for(lock, std::chrono::milliseconds(4000), [&] {
            return mod.job.done;
        });
        if (!finished) {
            lock.unlock();
            Revoke(mod, "unresponsive: the plugin did not finish loading");
            return;
        }
        if (!mod.job.error.empty()) {
            const std::string message = mod.job.error;
            lock.unlock();
            {
                std::lock_guard guard(mutex);
                mod.error = message;
            }
            Log("mods", "{}: {}", mod.name, message);
            Unload(mod);
            return;
        }
        lock.unlock();
        {
            std::lock_guard guard(mutex);
            mod.loads++;
            mod.loaded = true;
            arrived.push_back(mod.name);
            ++gfxLayerRevision;
            ++gfxTextureRevision;
        }
        Log("mods", "loaded {}{}", mod.name, (mod.loads > 1 ? " (reloaded)" : ""));
        layerVersion++;
    }

    void ModManager::Scan() {
        std::error_code ec;
        std::vector<std::string> present;
        std::vector<std::string> forced;
        bool all = false;
        std::vector<std::string> off;
        {
            std::lock_guard lock(mutex);
            forced.swap(reloadNames);
            all = reloadAll;
            reloadAll = false;
            off = disabled;
        }
        std::vector<fs::directory_entry> entries;
        const auto list = [&] {
            entries.clear();
            for (const auto& entry : fs::directory_iterator(directory, ec))
                entries.push_back(entry);
        };
        list();
        std::vector<fs::path> loose;
        for (const auto& entry : entries)
            if (entry.is_regular_file(ec) && entry.path().extension() == ".wasm")
                loose.push_back(entry.path());
        for (const fs::path& wasm : loose)
            MoveLooseWasm(directory, wasm);
        if (!loose.empty())
            list();
        std::vector<FoundMod> found;
        for (const auto& entry : entries) {
            const std::string fn = entry.path().filename().string();
            if (fn.starts_with(".") || fn.ends_with(".data"))
                continue;
            FoundMod f;
            f.source = entry.path();
            if (entry.is_directory(ec)) {
                f.name = fn;
                const Plugin* known = Find(f.name);
                if (ResolveModFolder(entry.path(), known ? &known->manifestFile : nullptr, f))
                    found.push_back(std::move(f));
            } else if (entry.is_regular_file(ec) && IsLuau(entry.path())) {
                // Keep the file at the path the user's editor has open.
                f.name = entry.path().stem().string();
                if (f.name.empty() || f.name.starts_with("."))
                    continue;
                f.root = entry.path().parent_path();
                f.wasm = entry.path();
                // Windows can list an old size and time for a file that an editor just saved.
                f.size = fs::file_size(f.wasm, ec);
                if (!ec)
                    f.stamp = fs::last_write_time(f.wasm, ec);
                if (ec)
                    continue;
                const auto sidecar = fs::path(f.wasm).replace_extension(".json");
                if (fs::is_regular_file(sidecar, ec)) {
                    f.manifest = sidecar;
                    const auto* known = Find(f.name);
                    f.manifestFile = ReadManifestFile(sidecar, known ? &known->manifestFile : nullptr);
                }
                found.push_back(std::move(f));
            } else if (entry.is_regular_file(ec) && IsArchive(entry.path())) {
                f.name = entry.path().stem().string();
                const fs::path unpacked = fs::path(directory) / ".unpacked" / f.name;
                if (std::ranges::any_of(found, [&](const FoundMod& o) {
                        return o.name == f.name;
                    }))
                    continue;
                const Plugin* known = Find(f.name);
                if (UnpackModArchive(entry.path(), unpacked, known ? known->archive : "", f.archive) &&
                    ResolveModFolder(unpacked, known ? &known->manifestFile : nullptr, f))
                    found.push_back(std::move(f));
            }
        }
        std::sort(found.begin(), found.end(), [](const FoundMod& a, const FoundMod& b) {
            if (a.name != b.name)
                return a.name < b.name;
            // An unrelated loose file cannot replace a packaged mod with the same ID.
            if (IsLuau(a.source) != IsLuau(b.source))
                return IsLuau(b.source);
            return a.source < b.source;
        });
        found.erase(std::unique(found.begin(), found.end(),
                                [](const FoundMod& a, const FoundMod& b) {
                                    return a.name == b.name;
                                }),
                    found.end());
        std::vector<const FoundMod*> candidates;
        std::vector<PluginDescriptor> descriptors;
        for (FoundMod& entry : found) {
            const std::string name = entry.name;
            present.push_back(name);
            const auto stamp = entry.stamp;
            const uintmax_t size = entry.size;
            Plugin* mod = Find(name);
            if (!mod) {
                auto created = std::make_unique<Plugin>();
                created->owner = this;
                created->name = name;
                mod = created.get();
                std::lock_guard lock(mutex);
                mods.push_back(std::move(created));
            }
            const bool scriptChanged =
                IsLuau(entry.wasm) &&
                (mod->path != entry.wasm.string() || mod->manifest != entry.manifest.string() ||
                 mod->manifestFile.stamp != entry.manifestFile.stamp ||
                 mod->manifestFile.size != entry.manifestFile.size);
            if (scriptChanged)
                mod->stamp = fs::file_time_type::min();
            if (mod->path != entry.wasm.string() || mod->root != entry.root.string() ||
                mod->manifest != entry.manifest.string()) {
                mod->path = entry.wasm.string();
                mod->root = entry.root.string();
                mod->manifest = entry.manifest.string();
                mod->meta.path.clear();
            }
            const bool force = all || std::ranges::find(forced, name) != forced.end();
            const bool changed = stamp != mod->stamp || size != mod->size;
            const bool sameManifest = entry.manifest.empty() || mod->manifestFile.Is(entry.manifestFile);
            mod->manifestFile = std::move(entry.manifestFile);
            mod->archive = std::move(entry.archive);
            mod->source = entry.source.string();
            const bool read = mod->meta.path.empty() || changed || force;
            if (read)
                ReadMeta(*mod);
            {
                std::lock_guard lock(mutex);
                ApplyApproval(*mod);
            }
            mod->enabled = std::ranges::find(off, name) == off.end() && !mod->needsApproval;
            const bool alive = mod->loaded || mod->thread.joinable();
            if (!mod->enabled) {
                const bool unload = alive || mod->stuck;
                if (unload)
                    Unload(*mod);
                if (mod->stuck) {
                    mod->stuck = false;
                    mod->revoked = false;
                }
                mod->stamp = stamp;
                mod->size = size;
                {
                    std::lock_guard lock(mutex);
                    mod->error.clear();
                }
                if (unload || !(read || sameManifest) || mod->meta.size != size ||
                    mod->meta.iconPath != FindIcon(*mod))
                    ReadMeta(*mod);
                continue;
            }
            if (!mod->meta.clientTarget) {
                if (alive || mod->stuck)
                    Unload(*mod);
                mod->stamp = stamp;
                mod->size = size;
                continue;
            }
            candidates.push_back(&entry);
            descriptors.push_back(mod->descriptor);
        }
        LoadInDependencyOrder(descriptors, [&](size_t i) -> std::string {
            const auto& entry = *candidates[i];
            const auto& name = entry.name;
            auto* mod = Find(name);
            const auto stamp = entry.stamp;
            const auto size = entry.size;
            const bool first = mod->stamp == fs::file_time_type::min();
            const bool force = all || std::ranges::find(forced, name) != forced.end();
            const bool changed = stamp != mod->stamp || size != mod->size;
            if (mod->error.starts_with("dependency: ")) {
                std::lock_guard lock(mutex);
                mod->error.clear();
            }
            const bool alive = mod->loaded || mod->thread.joinable();
            const bool needLoad =
                !mod->loaded && mod->error.empty() && !mod->stuck && !mod->thread.joinable();
            const bool reload = force || (changed && (autoReload || first || !mod->loaded));
            if (!reload && mod->loadingSince)
                FinishLoad(*mod, {});
            if (!reload && !needLoad)
                return mod->loaded && !mod->stuck ? "" : "load failed";
            if (reload && !first)
                Log("mods", "{}{}", name, (force ? " reloading" : " changed, reloading"));
            if (alive || mod->stuck) {
                const bool wasStuck = mod->stuck;
                Unload(*mod);
                if (wasStuck) {
                    std::lock_guard lock(mutex);
                    for (auto it = mods.begin(); it != mods.end(); ++it)
                        if (it->get() == mod) {
                            auto fresh = std::make_unique<Plugin>();
                            fresh->owner = this;
                            fresh->name = mod->name;
                            fresh->path = mod->path;
                            fresh->root = mod->root;
                            fresh->manifest = mod->manifest;
                            fresh->loads = mod->loads;
                            fresh->enabled = mod->enabled;
                            graveyard.push_back(std::move(*it));
                            *it = std::move(fresh);
                            mod = it->get();
                            break;
                        }
                }
            }
            mod->stamp = stamp;
            mod->size = size;
            Load(*mod);
            return mod->loaded && !mod->stuck ? "" : "load failed";
        });
        for (const auto& descriptor : descriptors) {
            if (descriptor.error.empty() || descriptor.error == "load failed")
                continue;
            auto* mod = Find(descriptor.id);
            if (mod->loaded || mod->thread.joinable())
                Unload(*mod);
            std::lock_guard lock(mutex);
            mod->error = "dependency: " + descriptor.error;
        }
        std::vector<std::unique_ptr<Plugin>> gone;
        {
            std::lock_guard lock(mutex);
            for (auto it = mods.begin(); it != mods.end();) {
                if (std::ranges::find(present, (*it)->name) == present.end()) {
                    gone.push_back(std::move(*it));
                    it = mods.erase(it);
                    ++gfxLayerRevision;
                    ++gfxTextureRevision;
                } else {
                    ++it;
                }
            }
        }
        for (auto& mod : gone) {
            Unload(*mod);
            if (mod->stuck)
                graveyard.push_back(std::move(mod));
        }
    }

    std::string ModManager::LocalServerPluginsJson() {
        auto list = json::Value::MakeArray();
        if (!running || tlsPlugin)
            return list.Dump();
        Scan();
        RefreshWanted();
        std::lock_guard lock(mutex);
        for (const auto& mod : mods) {
            if (IsLuau(mod->path) || !mod->enabled || mod->needsApproval || !mod->meta.serverTarget ||
                mod->manifestText.empty())
                continue;
            const auto& id = mod->name;
            if (id.empty() || id == "." || id == ".." || id.find_first_of("/\\:") != std::string::npos)
                continue;
            std::error_code ec;
            const auto path = fs::absolute(mod->path, ec);
            if (ec || !fs::is_regular_file(path, ec))
                continue;
            auto entry = json::Value::MakeObject();
            entry.Set("id", json::Value(id));
            entry.Set("path", json::Value(path.string()));
            entry.Set("manifest", json::Value(mod->manifestText));
            entry.Set("permissions", json::Value(static_cast<double>(mod->permissions)));
            list.Push(std::move(entry));
        }
        return list.Dump();
    }

    void ModManager::Update() {
        if (!running || tlsPlugin)
            return;
        const auto now = Clock::now();
        if (lastScan != Clock::time_point{} && now - lastScan < std::chrono::milliseconds(500))
            return;
        lastScan = now;
        const size_t before = arrived.size();
        Scan();
        RefreshWanted();
        size_t loaded = 0;
        bool pending = false;
        {
            std::lock_guard lock(mutex);
            for (const auto& mod : mods) {
                if (mod->loaded)
                    loaded++;
                else if (mod->meta.clientTarget && mod->enabled && !mod->needsApproval && mod->error.empty())
                    pending = true;
            }
        }
        if (!pending && loaded && (!modsSettled || loaded != settledCount)) {
            modsSettled = true;
            settledCount = loaded;
            Dispatch(abi::Event::ModsLoaded);
        } else if (!pending) {
            const std::vector<std::string> fresh(arrived.begin() + static_cast<std::ptrdiff_t>(before),
                                                 arrived.end());
            for (const std::string& name : fresh)
                DispatchToCancellable(name, abi::Event::ModsLoaded, {}, 250.0);
        }
    }

    std::vector<std::string> ModManager::TakeArrived() {
        return std::exchange(arrived, {});
    }

    void ModManager::RefreshWanted() {
        Subscriptions mask{};
        std::lock_guard lock(mutex);
        for (const auto& mod : mods)
            if (mod->loaded && !mod->stuck) {
                const Subscriptions s = mod->subs.Load();
                for (size_t i = 0; i < mask.size(); i++)
                    mask[i] |= s[i];
            }
        wanted.Store(mask);
    }

    void ModManager::Queue(abi::Event event, abi::Writer payload) {
        if (!Wants(event))
            return;
        PostMain([this, event, payload = std::move(payload)] {
            Dispatch(event, payload);
        });
    }

    void ModManager::PostMain(std::function<void()> task, ScopeId scope) {
        std::lock_guard lock(mutex);
        if (scope != 0 && !liveScopes.contains(scope))
            return;
        if (mainQueue.size() < 512)
            mainQueue.push_back({scope, std::move(task)});
    }

    void ModManager::Pump() {
        if (tlsPlugin)
            return;
        std::vector<MainTask> batch;
        {
            std::lock_guard lock(mutex);
            batch.swap(mainQueue);
        }
        for (auto& task : batch) {
            if (task.scope != 0) {
                std::lock_guard lock(mutex);
                if (!liveScopes.contains(task.scope))
                    continue;
            }
            task.run();
        }
        const auto now = Clock::now();
        if (now - lastFlush > std::chrono::milliseconds(500)) {
            lastFlush = now;
            std::lock_guard lock(mutex);
            for (auto& mod : mods)
                SaveSettings(*mod);
        }
    }
}
