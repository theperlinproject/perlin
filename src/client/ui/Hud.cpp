#include "client/ui/AssetServices.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/GuiScale.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/UiExpr.hpp"

#include "client/ui/HudRenderers.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "util/ResourcePaths.hpp"
#include "util/Resources.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/TextureLoader.hpp"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

namespace fs = std::filesystem;

namespace perlin::ui {
    namespace {
        double Now() {
            using Clock = std::chrono::steady_clock;
            static const auto start = Clock::now();
            return std::chrono::duration<double>(Clock::now() - start).count();
        }

        bool Write(const fs::path& path, const std::string& text) {
            std::error_code ec;
            fs::create_directories(path.parent_path(), ec);
            std::ofstream f(path, std::ios::binary);
            if (!f)
                return false;
            f << text;
            return true;
        }
    }

    std::string ExtractPackUi(const std::string& dataDir, const std::string& folder) {
        TexturePack& tp = TexturePack::Instance();
        const fs::path root = fs::path(dataDir) / "cache" / folder;
        std::error_code ec;
        fs::remove_all(root, ec);
        if (!tp.Active())
            return {};
        const std::vector<std::string> files = tp.ListFiles("ui", ".json");
        bool any = false;
        for (const std::string& rel : files) {
            const std::vector<std::string> layers = tp.ReadTextLayers(rel);
            if (layers.empty())
                continue;
            const fs::path out = root / rel;
            fs::create_directories(out.parent_path(), ec);
            std::ofstream f(out, std::ios::binary | std::ios::trunc);
            if (!f)
                continue;
            f << layers.front();
            any = true;
        }
        return any ? root.string() : std::string();
    }

    struct Hud::Prepared {
        std::unique_ptr<UiLibrary> library = std::make_unique<UiLibrary>();
        std::unique_ptr<Node> tree, crosshair;
        std::vector<std::string> server, rules;
        std::vector<std::pair<unsigned, Texture>> glyphs;
        uint32_t generation = 0;
        uint64_t textureGeneration = 0;
        int slot = 0;
        size_t nodes = 0;
    };

    Hud::Hud() = default;
    Hud::~Hud() = default;

    void Hud::WriteDefaults() {
        const fs::path file = fs::path(dataDir) / "ui_defaults" / "_perlin_java.json";
        std::error_code ec;
        if (javaStyle)
            Write(file, resources::ReadRequiredText(resources::path::kJavaHudOverrides));
        else
            fs::remove(file, ec);
    }

    void Hud::SetJavaStyle(bool java) {
        if (java == javaStyle && !dataDir.empty())
            return;
        javaStyle = java;
        if (dataDir.empty())
            return;
        WriteDefaults();
        reloadRequested = true;
    }

    bool Hud::Initialize(RenderContext& renderer, const std::string& vanilla, const std::string& data_dir,
                         bool allowEmpty) {
        dataDir = data_dir;
        vanillaRoot = vanilla;
        if (!backend.Initialize(renderer))
            return false;
        WriteDefaults();
        Log("ui", "font: {}", UiAssets::Instance().LoadFont(dataDir));
        std::error_code ec;
        fs::create_directories(fs::path(dataDir) / "ui", ec);

        BindAssetServices(services);
        services.factoryTemplate = [this](DeferredFactory& factory) {
            BuildReport report;
            auto compiled = CompileFactory(*library, factory, report);
            for (const auto& missing : report.missingControls)
                Log("ui", "missing control {}", missing);
            return compiled;
        };
        services.anim = &animHost;
        services.animDef = [this](const std::string& ref, const std::string& ns) -> json::Value {
            std::string full = ref;
            if (!full.empty() && full[0] == '@')
                full.erase(0, 1);
            if (!full.contains('.'))
                full = ns + "." + full;
            const auto cached = animCache.find(full);
            if (cached != animCache.end())
                return cached->second;
            BuildReport report;
            json::Value props = json::Value::MakeObject();
            if (auto node = BuildTree(*library, full, EngineRootVariables(), report))
                props = node->props;
            animCache[full] = props;
            return props;
        };
        data = std::make_unique<HudData>(state);
        RegisterHudRenderers(emitter, state, services);
        const bool built = Rebuild();
        return built || allowEmpty;
    }

    void Hud::UnloadLevelUi() {
        if (probeLaunched) {
            changeProbe.wait();
            probeLaunched = false;
        }
        backend.UnloadDocuments();
        tree.reset();
        crosshairTree.reset();
        library = std::make_unique<UiLibrary>();
        chatVisibilityExpressions.clear();
        animHost = AnimHost{};
        animCache.clear();
        state = HudState{};
        lastDoc = SceneDoc{};
        lastSignature = lastIncomingSignature = 0;
        cursorValid = false;
        reloadRequested = true;
    }

    void Hud::Shutdown() {
        backend.Shutdown();
        tree.reset();
    }

    namespace {
        void DecodeGlyphPages(const std::string& vanillaRoot, const std::vector<std::string>& server,
                              std::vector<std::pair<unsigned, Texture>>& out) {
            // Later glyph pages replace earlier pages, matching the texture stack.
            const auto readDir = [&](const std::string& dir) {
                std::error_code ec;
                for (const auto& entry : fs::directory_iterator(fs::path(dir) / "font", ec)) {
                    const std::string name = entry.path().filename().string();
                    unsigned page = 0;
                    if (name.size() != 12 || !name.starts_with("glyph_") || name.substr(8) != ".png" ||
                        std::sscanf(name.c_str() + 6, "%2x", &page) != 1)
                        continue;
                    Texture t;
                    if (!LoadTexture(entry.path().string(), t))
                        continue;
                    out.emplace_back(page, std::move(t));
                }
            };
            readDir(vanillaRoot);
            auto& pack = TexturePack::Instance();
            for (const auto& path : pack.ListFiles("font", ".png")) {
                const auto name = fs::path(path).filename().string();
                unsigned page = 0;
                if (name.size() != 12 || !name.starts_with("glyph_") || name.substr(8) != ".png" ||
                    std::sscanf(name.c_str() + 6, "%2x", &page) != 1)
                    continue;
                Texture t;
                if (pack.Load(path, t))
                    out.emplace_back(page, std::move(t));
            }
            for (const auto& dir : server)
                readDir(dir);
        }
    }

    std::unique_ptr<Hud::Prepared> Hud::Prepare(std::string data, std::string vanilla,
                                                std::vector<std::string> server, uint32_t generation,
                                                uint64_t textureGeneration, int slot) {
        auto ready = std::make_unique<Prepared>();
        ready->server = std::move(server);
        ready->generation = generation;
        ready->textureGeneration = textureGeneration;
        ready->slot = slot;
        DecodeGlyphPages(vanilla, ready->server, ready->glyphs);
        std::vector<std::string> roots;
        for (size_t i = ready->server.size(); i-- > 0;)
            roots.push_back(ready->server[i] + "/ui");
        // Never overwrite files which the currently published library might
        // lazily read. Alternate two extraction roots, one per snapshot.
        const auto packUi = ExtractPackUi(data, slot ? "pack_ui_hud_1" : "pack_ui_hud_0");
        if (!packUi.empty())
            roots.push_back(packUi + "/ui");
        roots.push_back(data + "/ui");
        roots.push_back(data + "/ui_defaults");
        roots.push_back(vanilla + "/ui");
        auto& library = *ready->library;
        library.DeferFormatColors();
        library.SetRoots(std::move(roots));
        if (!library.Scan()) {
            Log("ui", "no ui folder found under {}/ui (waiting for the Bedrock samples)", vanilla);
            return ready;
        }
        library.PreservePackHud(
            !ready->server.empty() ||
            (library.RootCount() > 3 && library.DefinedBefore("hud", library.RootCount() - 3)));
        const auto collectRules = [&](const auto& self, const Node& node) -> void {
            auto rules = ChatVisibilityRules(node.bindings);
            ready->rules.insert(ready->rules.end(), rules.begin(), rules.end());
            // Only plain chat labels/backgrounds; do not collect visibility from
            // additional card factories, whose inverse predicates select content.
            for (const auto& child : node.children) {
                if (child->name == "chat_background" || child->name == "chat_text" ||
                    child->name == "chat_item_stack" || child->name == "message_stack" ||
                    child->name == "text")
                    self(self, *child);
            }
        };
        for (const char* ref : {"hud.chat_label", "hud.chat_grid_item", "chat.messages_text"}) {
            BuildReport filterReport;
            auto label = BuildTree(library, ref, EngineRootVariables(), filterReport, true);
            if (label)
                collectRules(collectRules, *label);
        }
        BuildReport report;
        auto built = BuildTree(library, "hud.hud_screen", EngineRootVariables(), report, true);
        for (const std::string& problem : library.Problems())
            Log("ui", "{}", problem);
        for (const std::string& missing : report.missingControls)
            Log("ui", "missing control {}", missing);
        ready->tree = std::move(built);
        if (ready->tree) {
            BuildReport crossReport;
            ready->crosshair = BuildTree(library, "hud_crosshair.hud_crosshair_screen", EngineRootVariables(),
                                         crossReport, true);
        }
        ready->nodes = report.nodes;
        return ready;
    }

    bool Hud::Publish(std::unique_ptr<Prepared> ready) {
        if (!ready || !ready->tree)
            return false;
        tree = std::move(ready->tree);
        crosshairTree = std::move(ready->crosshair);
        library = std::move(ready->library);
        library->PublishFormatColors();
        chatVisibilityExpressions = std::move(ready->rules);
        builtPackDirs = std::move(ready->server);
        builtPackDirsKnown = true;
        packUiSlot = ready->slot;
        auto& font = McFont::Instance();
        font.ClearGlyphPages();
        for (auto& [page, t] : ready->glyphs)
            font.AddGlyphPage(page, t.pixels, t.width, t.height);
        if (!ready->glyphs.empty())
            Log("ui", "glyph pages: {} loaded", ready->glyphs.size());
        cursorEmitter.Register("cursor_renderer", [this](const LNode& n, SceneWriter&) {
            cursorCenterX = n.ax + n.w * 0.5f;
            cursorCenterY = n.ay + n.h * 0.5f;
            cursorValid = true;
        });
        cursorValid = false;
        lastSignature = 0;
        animCache.clear();
        animHost.recs.clear();
        animHost.bindingRecs.clear();
        animHost.destroyed.clear();
        rebuilds++;
        Log("ui", "hud built: {} controls from {} files", ready->nodes, library->FileCount());
        return true;
    }

    bool Hud::Rebuild() {
        auto& packs = ServerPacks::Instance();
        return Publish(Prepare(dataDir, vanillaRoot, packs.Directories(), packs.Generation(),
                               TexturePack::Instance().Generation(), 1 - packUiSlot));
    }

    bool Hud::PollRebuild() {
        auto& packs = ServerPacks::Instance();
        if (rebuildJob.valid()) {
            if (rebuildJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return false;
            std::unique_ptr<Prepared> ready;
            try {
                ready = rebuildJob.get();
            } catch (const std::exception& e) {
                Log("ui", "background HUD preparation failed: {}", e.what());
            }
            if (ready && !reloadRequested && !packs.Mounting() && ready->generation == packs.Generation() &&
                ready->textureGeneration == TexturePack::Instance().Generation()) {
                if (!ready->tree)
                    return false;
                UiAssets::Instance().ClearItemCache();
                UiAssets::Instance().LoadFont(dataDir);
                backend.ReloadTextures();
                return Publish(std::move(ready));
            }
            reloadRequested = true;
        }
        if (!reloadRequested || packs.Mounting() || probeLaunched)
            return false;
        const uint32_t generation = packs.Generation();
        auto server = packs.Directories();
        if (packs.Generation() != generation || packs.Mounting())
            return false;
        const auto textureGeneration = TexturePack::Instance().Generation();
        reloadRequested = false;
        rebuildJob = std::async(std::launch::async, &Hud::Prepare, dataDir, vanillaRoot, std::move(server),
                                generation, textureGeneration, 1 - packUiSlot);
        return false;
    }

    int Hud::Update(const HudState& incoming, int fbW, int fbH, int guiScaleOption) {
        if (!backend.Ready())
            return 1;
        const uint64_t incomingSignature = HudSignature(incoming);
        const bool stateChanged = incomingSignature != lastIncomingSignature;
        lastIncomingSignature = incomingSignature;
        if (stateChanged)
            state = incoming;
        if (incoming.itemNameSerial != lastItemNameSerial) {
            lastItemNameSerial = incoming.itemNameSerial;
            for (auto it = animHost.recs.begin(); it != animHost.recs.end();)
                it = it->first.contains("item_name") || it->first.contains("item_text")
                         ? animHost.recs.erase(it)
                         : std::next(it);
            lastSignature = 0;
        }

        scale = JavaGuiScale(fbW, fbH, guiScaleOption);
        const float newW = static_cast<float>(ScaledGuiExtent(fbW, scale));
        const float newH = static_cast<float>(ScaledGuiExtent(fbH, scale));
        const bool resized = newW != guiW || newH != guiH || fbW != lastFbW || fbH != lastFbH;
        guiW = newW;
        guiH = newH;
        state.guiW = guiW;
        state.guiH = guiH;
        if (resized)
            lastIncomingSignature = 0;
        lastFbW = fbW;
        lastFbH = fbH;
        backend.Resize(static_cast<int>(guiW), static_cast<int>(guiH), scale);

        const double now = Now();
        bool rebuilt = false;
        if (const uint32_t packs = ServerPacks::Instance().Generation(); packs != serverPackGeneration) {
            serverPackGeneration = packs;
            serverPacksChangedAt = now;
        }

        if (serverPacksChangedAt >= 0.0 && now - serverPacksChangedAt > 0.3 &&
            !ServerPacks::Instance().Mounting()) {
            serverPacksChangedAt = -1.0;
            // A new generation can replace files in an existing extraction directory.
            reloadRequested = true;
        }
        if (probeLaunched && changeProbe.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            reloadRequested = changeProbe.get() || reloadRequested;
            probeLaunched = false;
        }
        if (!tree && !rebuildJob.valid() && !probeLaunched && now - sinceCheck > 3.0) {
            sinceCheck = now;
            reloadRequested = true;
        }
        if (!reloadRequested && !rebuildJob.valid() && !probeLaunched && now - sinceCheck > 3.0) {
            sinceCheck = now;
            changeProbe = std::async(std::launch::async, [lib = library.get()] {
                return lib->Changed();
            });
            probeLaunched = true;
        }
        rebuilt = PollRebuild();
        if (!tree)
            return scale;
        if (crosshairTree && (!cursorValid || resized || rebuilt)) {
            cursorValid = false;
            UiServices crossServices = services;
            crossServices.anim = nullptr;
            auto crossEvaluated = EvaluateTree(*crosshairTree, *data, crossServices, guiW, guiH);
            cursorEmitter.Emit(*crossEvaluated, guiW, guiH);
        }
        if (!cursorValid) {
            cursorCenterX = guiW * 0.5f;
            cursorCenterY = guiH * 0.5f;
            cursorValid = true;
        }

        animHost.now = now;
        const bool animTick = animHost.animating && now - lastAnimEval >= 1.0 / 60.0;
        const uint64_t signature = stateChanged || resized || rebuilt ? HudSignature(state) : lastSignature;
        if (!rebuilt && !resized && !animTick && signature == lastSignature &&
            fontVersion == uint64_t(McFont::Instance().Version()) + TenFont::Revision() &&
            filterVersion == HudFilterVersion()) {
            backend.Update();
            return scale;
        }
        lastSignature = signature;
        lastAnimEval = now;
        fontVersion = uint64_t(McFont::Instance().Version()) + TenFont::Revision();
        filterVersion = HudFilterVersion();

        auto evaluated = EvaluateTree(*tree, *data, services, guiW, guiH);
        lastDoc = emitter.Emit(*evaluated, guiW, guiH);
        AppendScreenAnimation(state, lastDoc);
        std::string error;
        if (!backend.SetDocument(lastDoc, error)) {
            Log("ui", "{}", error);
        }
        if (!dumped || rebuilt) {
            dumped = true;
            Write(fs::path(dataDir) / "ui_generated" / "hud.txt", DumpScene(lastDoc));
            for (const std::string& u : emitter.UnknownRenderers())
                Log("ui", "custom renderer not implemented: {}", u);
        }
        backend.Update();
        return scale;
    }

    void Hud::UpdateOverlay(int fbW, int fbH, int guiScaleOption) {
        if (!backend.Ready())
            return;
        scale = JavaGuiScale(fbW, fbH, guiScaleOption);
        backend.Resize(ScaledGuiExtent(fbW, scale), ScaledGuiExtent(fbH, scale), scale);
        backend.Update();
    }

    void Hud::Render() {
        if (!backend.Ready() || (!tree && !backend.HasOverlay() && !backend.HasExitOverlay()))
            return;
        backend.Render();
    }
}
