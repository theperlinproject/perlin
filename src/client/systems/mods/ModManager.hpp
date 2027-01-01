#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "perlin/abi.hpp"
#include "perlin/host.hpp"
#include "host/PluginCore.hpp"

namespace perlin::mods {
    struct ModInfo {
        std::string name;
        bool enabled = true;
        bool clientTarget = true, serverTarget = false;
        std::string state;
        std::string error;
        int loads = 0;
        std::string displayName, description, version, author, website, iconPath, path;
        std::string source; // the archive or folder in the folder of mods
        std::string updateUrl, updateAsset;
        std::vector<std::string> hooks;
        std::vector<std::string> permissions;
        uint64_t size = 0;
        uint32_t lastEventId = 0;
        double lastEventMs = 0;
        uint64_t observedEvents = 0;
        double averageEventMs = 0, peakEventMs = 0;
        std::string arch;
        uint32_t apiRevision = 0;
        bool hasSettings = false;
        uint32_t requested = 0;
        bool needsApproval = false;
        int priority = 0;
        double frameRate = 0;
    };

    struct PluginCommand {
        std::string plugin, name, usage, description;
    };

    struct PluginKey {
        std::string plugin, id, label, binding;
        bool ctrl = false, shift = false, alt = false;
        abi::KeyContext context = abi::KeyContext::InGame;
    };

    struct UiLayer {
        std::string plugin, name;
        int z = 0;
        std::vector<uint8_t> commands;
        uint64_t serial = 0;
    };

    struct GfxLayer {
        std::string plugin, name;
        int z = 0;
        std::shared_ptr<const std::vector<uint8_t>> data;
        uint64_t serial = 0;
        bool visible = true, streaming = false;
        float translateX = 0, translateY = 0, scaleX = 1, scaleY = 1;
    };
    struct GfxTexture {
        std::string plugin;
        uint32_t id = 0;
        int width = 0, height = 0;
        bool linear = true;
        uint64_t version = 0;
        std::shared_ptr<const std::vector<uint8_t>> rgba;
        uint64_t rectFrom = 0;
        int rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0;
    };

    struct CallContext {
        std::string plugin;
        uint32_t permissions = 0;
        std::string storageRoot;
        void* user = nullptr;

        uint32_t apiRevision = 0;
        uint32_t outputCapacity = UINT32_MAX;
    };

    using OpHandler = std::function<abi::Status(CallContext&, abi::Reader&, abi::Writer&)>;

    using ScopeId = uint64_t;

    class ModManager {
    public:
        static ModManager& Instance();

        ModManager();
        ModManager(const ModManager&) = delete;
        ModManager& operator=(const ModManager&) = delete;
        ~ModManager();

        void Start(const std::string& directory);
        void Stop();
        void SetDisabled(const std::vector<std::string>& names);
        void SetApproved(const std::vector<std::string>& entries);
        static uint32_t DangerousMask();
        std::vector<ModInfo> List() const;
        // Main-thread snapshot of enabled, approved server-targeted plugins for a new local world session.
        std::string LocalServerPluginsJson();
        std::string Directory() const {
            return directory;
        }
        void ReloadAll();
        void ReloadMod(const std::string& name);
        // Stops a mod and deletes it from the folder of mods. What the mod saved stays. For the thread that
        // calls Update. When the files cannot be deleted, the mod starts again and the error says why.
        bool RemoveMod(const std::string& name, std::string& error);
        void SetAutoReload(bool value) {
            autoReload = value;
        }
        // Called on the manager thread after an instance loses its registrations.
        void SetCleanup(ScopeId scope, std::function<void(const std::string&)> callback);
        void NotifyCleanup(const std::string& plugin);

        void SetEnvironment(const std::string& gameVersion, const std::string& platform);
        ScopeId OpenScope();
        void CloseScope(ScopeId scope);
        void Register(abi::Op op, OpHandler handler, ScopeId scope = 0);
        abi::Status InvokeOp(abi::Op op, CallContext& ctx, abi::Reader& reader, abi::Writer& writer);
        bool HasOp(abi::Op op) const {
            std::shared_lock lock(opsMutex);
            return ops.contains(static_cast<uint32_t>(op));
        }
        void MarkDeclaredOnly(abi::Op op) {
            std::unique_lock lock(opsMutex);
            declaredOnly.insert(static_cast<uint32_t>(op));
        }
        template <abi::Op O, class Fn> void Handle(Fn&& fn, ScopeId scope = 0) {
            Register(O, abi::host::Typed<O, CallContext>(std::forward<Fn>(fn)), scope);
        }
        template <abi::Event E> bool Dispatch(const abi::payload_t<E>& payload, double budgetMs = 250.0) {
            return Dispatch(E, abi::host::Encode<E>(payload), budgetMs);
        }
        void Update();
        // The mods that started since the last call, also after a reload. For the thread that calls Update.
        std::vector<std::string> TakeArrived();

        bool Dispatch(abi::Event event, const abi::Writer& payload, double budgetMs = 250.0);
        bool Dispatch(abi::Event event, double budgetMs = 250.0) {
            return Dispatch(event, abi::Writer{}, budgetMs);
        }
        bool WantsEvent(abi::Event event) const;
        bool DispatchToCancellable(const std::string& plugin, abi::Event event, const abi::Writer& payload,
                                   double budgetMs = 50.0);
        void DispatchTo(const std::string& plugin, abi::Event event, const abi::Writer& payload,
                        double budgetMs = 250.0);

        std::vector<PluginCommand> Commands() const;
        std::vector<PluginKey> Keys() const;
        void SetKeyBinding(const std::string& plugin, const std::string& id, const std::string& binding);
        std::vector<UiLayer> Layers() const;
        uint64_t LayerVersion() const {
            return layerVersion.load();
        }
        uint64_t GfxLayerRevision() const {
            return gfxLayerRevision.load();
        }
        uint64_t GfxTextureRevision() const {
            return gfxTextureRevision.load();
        }
        // Updates in registry order. Returns true if the caller must rebuild draw order.
        bool UpdateGfxLayers(std::vector<GfxLayer>& snapshot);
        std::vector<GfxTexture> GfxTextures() const;
        // A gfx texture that the client fills for a plugin. Zero makes a new one, the size may change later.
        // Returns its id, or zero when there is no room or the plugin destroyed it.
        uint32_t ShareGfxTexture(const std::string& plugin, uint32_t id, int width, int height, bool linear,
                                 std::vector<uint8_t> rgba);
        // Whether the plugin has a ui or gfx layer with this name.
        bool HasLayer(const std::string& plugin, const std::string& name) const;
        bool GrabsMouse() const {
            return grabMouse.load();
        }
        bool GrabsKeyboard() const {
            return grabKeyboard.load();
        }
        std::vector<std::string> GrabbingPlugins() const;
        void ReleaseGrabs();
        uint64_t CommandVersion() const {
            return commandVersion.load();
        }
        bool HasPlugins() const;

        bool HasSettings(const std::string& plugin) const;
        std::vector<abi::SettingDef> Settings(const std::string& plugin) const;
        bool ChangeSetting(const std::string& plugin, const std::string& id, const std::string& value);
        void ResetSettings(const std::string& plugin);
        void SettingsClosed(const std::string& plugin);

        void PostMain(std::function<void()> task, ScopeId scope = 0);
        using ImageLoader =
            std::function<bool(const std::string& path, int& width, int& height, std::vector<uint8_t>& rgba)>;
        void SetImageLoader(ImageLoader loader, ScopeId scope = 0);
        void Queue(abi::Event event, abi::Writer payload);
        bool Wants(abi::Event event) const {
            return wanted.Has(event);
        }
        void Pump();
        bool HasPermission(const std::string& plugin, abi::Permission p) const;
        uint64_t Tick() const {
            return tickCounter.load();
        }
        void SetTick(uint64_t t) {
            tickCounter = t;
        }
        void NoteLayerChange() {
            layerVersion++;
        }

    private:
        struct Plugin;
        struct FrameSnapshot;
        bool FinishAsync(Plugin& mod, bool wait);
        bool FinishEvent(Plugin& mod, std::unique_lock<std::mutex>& lock);
        void DispatchFrame(const std::vector<Plugin*>& plugins, const abi::Writer& payload, double budgetMs);
        std::shared_ptr<const FrameSnapshot> CaptureFrame();
        std::atomic<uint64_t> eventCpuNs{0};
        int64_t frameDebtNs = 0;
        size_t frameCursor = 0;
        mutable std::mutex mutex;
        ImageLoader imageLoader;
        AtomicSubscriptions wanted{Subscriptions{}};
        bool modsSettled = false;
        size_t settledCount = 0;
        std::vector<std::string> arrived;
        void RefreshWanted();
        void Scan();
        void Load(Plugin& mod);
        void FinishLoad(Plugin& mod, std::chrono::milliseconds patience);
        static bool AwaitGame(Plugin& mod);
        void Unload(Plugin& mod);
        void ReadMeta(Plugin& mod);
        std::string FindIcon(const Plugin& mod) const;
        void ApplyApproval(Plugin& mod);
        std::map<std::string, uint32_t> approved;
        bool Call(Plugin& mod, abi::Event event, const abi::Writer& payload, double budgetMs,
                  bool& cancelled);
        int32_t HostCall(Plugin& mod, uint32_t op, const uint8_t* in, uint32_t inLen, uint8_t* out,
                         uint32_t outCap);
        void ClearRegistrations(Plugin& mod);
        void Revoke(Plugin& mod, const std::string& why);
        void RevokeStalled(Plugin& mod);
        void Retire(Plugin& mod);
        std::string KeysFile(const Plugin& mod) const;
        void RegisterCore();
        void RegisterGfxOps();
        void RegisterBatchOps();
        void RegisterExtensionOps();
        abi::Status InvokeOpLocked(abi::Op, CallContext&, abi::Reader&, abi::Writer&);
        std::atomic<uint64_t> gfxLayerRevision{1}, gfxTextureRevision{1};
        uint64_t gfxVersion = 0; // guarded by mutex; never reused across plugin reloads
        void LoadKeys(Plugin& mod);
        void SaveKeys(const Plugin& mod) const;
        Plugin* Find(const std::string& name) const;
        static void Worker(ModManager* self, Plugin* mod);
        void WorkerLoad(Plugin& mod);
        void RunEvent(Plugin& mod);
        void CallMod(Plugin& mod);
        void WorkerFree(Plugin& mod);
        void Spawn(Plugin& mod);
        std::string SettingsFile(const Plugin& mod) const;
        void LoadSettings(Plugin& mod);
        void ApplySavedSettings(Plugin& mod);
        void SaveSettings(Plugin& mod);
        void RegisterSettingOps();

        std::string directory;
        std::atomic<bool> running{false};
        std::vector<std::unique_ptr<Plugin>> mods;
        std::vector<std::unique_ptr<Plugin>> graveyard;
        std::vector<std::string> disabled;
        struct OpEntry {
            OpHandler handler;
            uint32_t permissions = 0;
            ScopeId scope = 0;
        };
        mutable std::shared_mutex opsMutex;
        std::unordered_map<uint32_t, OpEntry> ops;
        std::set<ScopeId> liveScopes;
        ScopeId nextScope = 1;
        ScopeId imageLoaderScope = 0;
        std::map<ScopeId, std::function<void(const std::string&)>> cleanupHooks;
        std::set<uint32_t> declaredOnly;
        std::string gameVersion, platform;
        bool reloadAll = false;
        std::vector<std::string> reloadNames;
        std::atomic<bool> autoReload{true};
        std::atomic<uint64_t> layerVersion{1};
        std::atomic<bool> grabMouse{false}, grabKeyboard{false};
        void RefreshGrabs();
        std::atomic<uint64_t> commandVersion{1};
        std::atomic<uint64_t> tickCounter{0};
        std::chrono::steady_clock::time_point lastScan;
        struct MainTask {
            ScopeId scope = 0;
            std::function<void()> run;
        };
        std::vector<MainTask> mainQueue;
        std::chrono::steady_clock::time_point lastFlush;
        friend struct HostBridge;
        friend struct ModApiTestAccess;
    };

    class OpScope {
    public:
        explicit OpScope(ModManager& m) : manager(m), id(m.OpenScope()) {}
        OpScope(const OpScope&) = delete;
        OpScope& operator=(const OpScope&) = delete;
        ~OpScope() {
            manager.CloseScope(id);
        }

        ScopeId Id() const {
            return id;
        }
        void Register(abi::Op op, OpHandler handler) {
            manager.Register(op, std::move(handler), id);
        }
        template <abi::Op O, class Fn> void Handle(Fn&& fn) {
            manager.Handle<O>(std::forward<Fn>(fn), id);
        }
        void PostMain(std::function<void()> task) {
            manager.PostMain(std::move(task), id);
        }
        void SetImageLoader(ModManager::ImageLoader loader) {
            manager.SetImageLoader(std::move(loader), id);
        }

    private:
        ModManager& manager;
        ScopeId id;
    };
}
