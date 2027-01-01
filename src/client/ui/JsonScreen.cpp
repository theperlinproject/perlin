#include "client/ui/AssetServices.hpp"
#include "client/ui/JsonScreen.hpp"
#include "util/ResourcePaths.hpp"
#include "util/Resources.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/HudData.hpp"
#include "client/ui/UiAnimation.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/TextTokens.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/UiPatches.hpp"
#include "util/Paths.hpp"

#include <iterator>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cctype>
#include <map>
#include <thread>
#include "util/Log.hpp"

namespace perlin::ui {
    namespace {

        std::string Digest(const json::Value& v) {
            return v.Dump();
        }

        const std::string& ScreenDefaults() {
            static const std::string defaults =
                resources::ReadRequiredText(resources::path::kUiScreenDefaults);
            return defaults;
        }
    }

    bool ParseJsonButton(const std::string& hoverId, JsonButton& out) {
        const std::string prefix = kJsonButtonPrefix;
        if (!hoverId.starts_with(prefix))
            return false;
        std::string rest = hoverId.substr(prefix.size());
        out.index = -1;
        if (const size_t colon = rest.rfind(':'); colon != std::string::npos) {
            const std::string tail = rest.substr(colon + 1);
            if (!tail.empty() && std::ranges::all_of(tail, [](unsigned char c) {
                    return std::isdigit(c);
                })) {
                out.index = std::stoi(tail);
                rest.resize(colon);
            }
        }
        out.id = std::move(rest);
        return !out.id.empty();
    }

    bool ScreenData::Global(const std::string& name, json::Value& out) const {
        if (auto it = globals.find(name); it != globals.end()) {
            out = it->second;
            return true;
        }
        return (fallback && fallback(name, out)) || patches::Binding(name, out);
    }

    int ScreenData::CollectionSize(const std::string& collection) const {
        auto it = collections.find(collection);
        return it == collections.end() ? 0 : static_cast<int>(it->second.size());
    }

    bool ScreenData::CollectionValue(const std::string& collection, int index, const std::string& binding,
                                     json::Value& out) const {
        auto it = collections.find(collection);
        if (it == collections.end() || index < 0 || index >= static_cast<int>(it->second.size()))
            return false;
        const Row& row = it->second[static_cast<size_t>(index)];
        auto v = row.find(binding);
        if (v == row.end())
            return false;
        out = v->second;
        return true;
    }

    std::vector<FactoryItem> ScreenData::Factory(const std::string& name) const {
        auto it = factories.find(name);
        return it == factories.end() ? std::vector<FactoryItem>{} : it->second;
    }

    std::string ScreenData::Signature() const {

        std::string out;
        std::map<std::string, const json::Value*> g;
        for (const auto& [k, v] : globals)
            g[k] = &v;
        for (const auto& [k, v] : g)
            out += k + "=" + Digest(*v) + ";";
        std::map<std::string, const std::vector<Row>*> c;
        for (const auto& [k, v] : collections)
            c[k] = &v;
        for (const auto& [k, rows] : c) {
            out += "[" + k + "]";
            for (const Row& row : *rows) {
                std::map<std::string, const json::Value*> r;
                for (const auto& [rk, rv] : row)
                    r[rk] = &rv;
                for (const auto& [rk, rv] : r)
                    out += rk + "=" + Digest(*rv) + ",";
                out += "|";
            }
        }
        for (const auto& [k, items] : factories) {
            out += "{" + k + "}";
            for (const FactoryItem& f : items)
                out += f.id + "/" + f.collection + "/" + std::to_string(f.index) + ",";
        }
        return out;
    }

    JsonScreens& JsonScreens::Instance() {
        static JsonScreens screens;
        return screens;
    }

    JsonScreens::JsonScreens() {
        BindAssetServices(services);
        services.factoryTemplate = [this](DeferredFactory& factory) {
            if (factory.attempted)
                return factory.compiled;
            BuildReport report;
            auto compiled = CompileFactory(library, factory, report);
            for (const auto& missing : report.missingControls)
                Log("ui", "missing control {}", missing);
            if (compiled)
                PrepareMenu(library, animCache, *compiled);
            return compiled;
        };
        factoryTemplates.Bind(
            services,
            [this]() -> UiLibrary& {
                return library;
            },
            [this](Node& node) {
                PrepareMenu(library, animCache, node);
            });
        services.anim = &anim;
        services.animDef = [this](const std::string& ref, const std::string& ns) -> json::Value {
            return ResolveAnimation(library, animCache, ref, ns);
        };
        emitter.Register("inventory_item_renderer", [this](const LNode& n, SceneWriter& w) {
            const auto table = items.find(n.collection);
            if (table == items.end() || n.index < 0 || n.index >= static_cast<int>(table->second.size()))
                return;
            const HudItem& item = table->second[static_cast<size_t>(n.index)];
            if (!item.Empty())
                w.Item(n.ax, n.ay, n.w, n.h, n.layer, item.Key(), n.alpha, item.enchanted);
        });
        emitter.Register("paper_doll_renderer", [this](const LNode& n, SceneWriter& w) {
            if (paperDoll.empty())
                return;

            const float aspect = 240.0f / 400.0f;
            float h = n.h * 0.78f, wd = h * aspect;
            if (wd > n.w) {
                wd = n.w;
                h = wd / aspect;
            }
            dollX = n.ax + (n.w - wd) * 0.5f;
            dollY = n.ay + n.h - h;
            dollW = wd;
            dollH = h;
            ImageStyle style;
            style.id = "paper_doll";
            w.Image(dollX, dollY, wd, h, n.layer, "mchead:" + paperDoll, style);
        });
    }

    JsonScreens::~JsonScreens() {
        if (changeProbe.valid())
            changeProbe.wait();
        if (worker.joinable())
            worker.join();
    }

    void JsonScreens::Reset() {
        if (changeProbe.valid()) {
            changeProbe.wait();
            changeProbe = {};
        }
        lastProbe = {};
        if (worker.joinable())
            worker.join();
        std::lock_guard lock(mutex);
        state = 0;
        key.clear();
        evalCache.Reset();
        trees.clear();
        failed.clear();
        overriddenNs.clear();
        library = UiLibrary{};
        anim = AnimHost{};
        animCache.clear();
        factoryTemplates.Clear();
        items.clear();
        paperDoll.clear();
        dollX = dollY = dollW = dollH = 0;
        generation++;
    }

    void JsonScreens::Warm(const std::vector<std::string>& serverPackDirs) {
        const std::string data = paths::DataDir();
        std::string wanted;
        for (const std::string& d : serverPackDirs)
            wanted += d + "|";
        wanted += data + "|" + UiAssets::Instance().VanillaRoot() + "|" +
                  std::to_string(TexturePack::Instance().Generation()) + "|" +
                  std::to_string(ServerPacks::Instance().Generation()) + "|" +
                  std::to_string(patches::Revision());

        if (changeProbe.valid()) {
            if (changeProbe.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            bool changed = false;
            try {
                changed = changeProbe.get();
            } catch (...) {}
            if (changed && wanted == key) {
                Log("screens", "ui files changed, reloading");
                key.clear();
            }
        }
        if (state.load() == 2 && wanted == key) {
            const auto now = std::chrono::steady_clock::now();
            if (now - lastProbe >= std::chrono::seconds(3)) {
                lastProbe = now;
                // Changed reads only the immutable scan stamps and root list. The
                // evaluator may continue building trees while the probe runs.
                changeProbe = std::async(std::launch::async, [this] {
                    return library.Changed();
                });
            }
            return;
        }
        if (state.load() == 1 || (state.load() != 0 && wanted == key))
            return;
        if (worker.joinable())
            worker.join();
        key = wanted;
        state = 1;

        std::vector<std::string> roots;
        for (size_t i = serverPackDirs.size(); i-- > 0;)
            roots.push_back(serverPackDirs[i] + "/ui");
        std::ranges::copy(ExtractPackUi(data, "pack_ui_screens"), std::back_inserter(roots));
        roots.push_back(data + "/ui");
        roots.push_back(data + "/ui_defaults");
        roots.push_back(UiAssets::Instance().VanillaRoot() + "/ui");
        patches::AddRoots(roots);
        {
            std::error_code ec;
            std::filesystem::create_directories(data + "/ui_defaults", ec);
            std::ofstream(data + "/ui_defaults/_perlin_screens.json", std::ios::binary | std::ios::trunc)
                << ScreenDefaults();
        }

        worker = std::thread([this, roots]() {
            std::lock_guard lock(mutex);
            library.SetRoots(roots);
            evalCache.Reset();
            trees.clear();
            failed.clear();
            animCache.clear();
            factoryTemplates.Clear();
            anim.recs.clear();
            if (!library.Scan()) {
                Log("screens", "no ui folder yet (waiting for the Bedrock samples)");
                state = 3;
                return;
            }
            generation++;
            state = 2;
            Log("screens", "ui stack ready: {} files, {} namespaces, {} roots", library.FileCount(),
                library.NamespaceCount(), roots.size());
        });
    }

    uint64_t JsonScreens::Generation() const {
        return generation.load() * 1000003ull + i18n::Lang::Get().Version();
    }

    bool JsonScreens::WaitReady(int timeoutMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (state.load() == 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return Ready();
    }

    const Node* JsonScreens::Tree(const std::string& reference, const Vars* rootVars) {
        std::string key = reference;
        if (rootVars) {
            std::map<std::string, std::string> ordered;
            for (const auto& [name, value] : *rootVars)
                ordered[name] = value.Dump();
            for (const auto& [name, value] : ordered)
                key += "|" + name + "=" + value;
        }
        if (auto it = trees.find(key); it != trees.end())
            return it->second.get();
        if (failed.contains(key))
            return nullptr;
        if (trees.size() > 64) {
            evalCache.Reset();
            trees.clear();
        }
        Vars vars = EngineRootVariables();
        if (rootVars)
            for (const auto& [name, value] : *rootVars)
                vars[name] = value;
        BuildReport report;
        auto built = BuildTree(library, reference, vars, report, true);
        if (!built) {
            Log("screens", "{} could not be built", reference);
            failed.insert(key);
            return nullptr;
        }
        PrepareMenu(library, animCache, *built);
        std::cout << "[screens] built " << reference << ": " << report.nodes << " controls";
        if (!report.missingControls.empty())
            std::cout << ", " << report.missingControls.size() << " missing references";
        std::cout << std::endl;
        for (const std::string& m : report.missingControls)
            Log("screens", "  missing {}", m);
        const Node* raw = built.get();
        trees[key] = std::move(built);
        return raw;
    }

    bool JsonScreens::Overridden(const std::string& ns) const {
        if (state.load() != 2)
            return false;

        const size_t count = library.RootCount();
        return count > 3 && library.DefinedBefore(ns, count - 3);
    }

    namespace {
        void DumpTreeText(const LNode& n, int depth, std::string& out);
    }

    bool JsonScreens::Build(const std::string& reference, const ScreenData& data, int guiW, int guiH,
                            float scroll, SceneDoc& doc, const Vars* rootVars) {
        if (state.load() != 2)
            return false;
        std::lock_guard lock(mutex);
        const Node* tree = Tree(reference, rootVars);
        if (!tree)
            return false;
        using Clock = std::chrono::steady_clock;
        static const auto start = Clock::now();
        anim.now = std::chrono::duration<double>(Clock::now() - start).count();
        services.scrollOffset = scroll;
        services.contentGeneration = Generation() ^
                                     (static_cast<uint64_t>(UiAssets::Instance().Generation()) << 40) ^
                                     ((uint64_t(McFont::Instance().Version()) + TenFont::Revision() +
                                       (uint64_t(TextTokenRevision() + patches::BindingRevision()) << 20))
                                      << 8);
        const LNode* root = EvaluateTree(*tree, data, services, evalCache, static_cast<float>(guiW),
                                         static_cast<float>(guiH));
        if (!root)
            return false;
        dollW = 0;
        if (std::getenv("PERLIN_TEST_TREE"))
            std::printf("[build] t=%.2f animating=%d rootAlpha=%.2f kids=%zu\n", anim.now,
                        anim.animating ? 1 : 0, root->alpha, root->kids.size());

        if (const char* treeDump = std::getenv("PERLIN_TEST_TREE")) {
            std::string text;
            DumpTreeText(*root, 0, text);
            std::ofstream out(treeDump, std::ios::binary);
            out << text;
        }
        doc = emitter.Emit(*root, static_cast<float>(guiW), static_cast<float>(guiH), EmitLayout::Screen);
        return true;
    }

    namespace {
        void DumpTreeText(const LNode& n, int depth, std::string& out) {
            const std::string pad(static_cast<size_t>(depth) * 2, ' ');
            char line[512];
            std::snprintf(line, sizeof(line), "%s%s [%s] abs=(%.1f,%.1f) %.1fx%.1f%s%s\n", pad.c_str(),
                          n.id.c_str(), n.type.c_str(), n.ax, n.ay, n.w, n.h, n.visible ? "" : " HIDDEN",
                          n.text.empty() ? "" : (" text=" + n.text).c_str());
            out += line;
            for (const auto& k : n.kids)
                DumpTreeText(*k, depth + 1, out);
        }
    }
}
