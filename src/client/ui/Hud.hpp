#pragma once
#include "client/ui/Crosshair.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/ui/HudData.hpp"
#include "client/systems/hud/HudState.hpp"
#include "client/ui/JsonUi.hpp"
#include "client/ui/UiBackend.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/UiLayout.hpp"

#include <algorithm>
#include <array>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <glm/vec2.hpp>
#include <optional>
#include <unordered_map>
#include <utility>

namespace perlin {
    class RenderContext;
    class TexturePack;
}

namespace perlin::ui {
    // The ui folders of the active texture packs, the top pack first.
    std::vector<std::string> ExtractPackUi(const std::string& dataDir, const std::string& folder);

    // A pack that replaces the HUD content drops F3, the Java sidebar and the subtitles. Adds them to the root
    // again and returns whether they were missing.
    bool RestoreOverlays(UiLibrary& library, Node& root);

    class Hud {
    public:
        Hud();
        ~Hud();

        bool Initialize(RenderContext& renderer, const std::string& vanillaRoot, const std::string& dataDir,
                        bool allowEmpty = false);
        void RequestReload() {
            reloadRequested = true;
        }
        bool HasLevelUi() const {
            return tree != nullptr;
        }
        void Shutdown();
        bool UnloadLevelUi(bool keepVanilla = false);

        int Update(const HudState& state, int framebufferW, int framebufferH, int guiScaleOption);
        void Render();

        bool Cursor(bool java, int attack, CursorLayers& layers) const {
            float dx = 0, dy = 0;
            const auto& center = hudCursor ? hudCursor : screenCursor;
            if (!center || !state.Shows(HudElement::Crosshair) ||
                !FilterHudElement("cursor_renderer", dx, dy))
                return false;
            if (!java) {
                layers = BedrockCursorLayers(center->x + dx, center->y + dy, unit);
                return true;
            }
            const float centerX = guiW * 0.5f + dx, centerY = guiH * 0.5f + dy;
            const auto rect = CrosshairRect(centerX, centerY, unit);
            const auto indicator = AttackIndicatorRect(centerX, centerY, unit);
            layers =
                BuildCursorLayers(rect.x, rect.y, rect.size, rect.size, attack, indicator.x, indicator.y);
            return true;
        }
        bool Ready() const {
            return backend.Ready() && tree != nullptr;
        }
        UiBackend& Overlay() {
            return backend;
        }
        void UpdateOverlay(int framebufferW, int framebufferH, int guiScaleOption);
        void FireUiEvent(const std::string& name) {
            animHost.Fire(name);
            animHost.animating = true;
            nextMotion = 0;
        }
        int OverlayScale() const {
            return scale;
        }
        float GuiWidth() const {
            return guiW;
        }
        float GuiHeight() const {
            return guiH;
        }
        int Scale() const {
            return scale;
        }
        // Framebuffer pixels per GUI unit; Scale() is the whole number above it.
        float Unit() const {
            return unit;
        }
        // A scale between the whole steps for the next updates, 0 for none.
        void SetExactScale(float exact) {
            exactScale = exact;
        }
        const std::vector<TouchSlotButton>& SlotButtons() const {
            return slotButtons;
        }
        const SceneDoc& LastDocument() const {
            return backend.Document();
        }
        size_t Rebuilds() const {
            return rebuilds;
        }
        struct LayoutWork {
            size_t passes = 0, controls = 0, rebuilt = 0;
            // Passes for each part of the state, and at the end those for animations.
            std::array<size_t, static_cast<size_t>(HudPart::Count) + 1> causes{};

            std::string_view MainCause() const {
                return HudPartName(static_cast<HudPart>(std::ranges::max_element(causes) - causes.begin()));
            }
        };
        // Since the last call.
        LayoutWork TakeLayoutWork() {
            return std::exchange(layoutWork, {});
        }
        void Reload() {
            reloadRequested = true;
        }
        const std::vector<std::string>& ChatVisibilityExpressions() const {
            return chatVisibilityExpressions;
        }
        const std::shared_ptr<const Node>& ChatRows(bool open) const {
            return open || !hudChatRows ? openChatRows : hudChatRows;
        }
        bool Overrides(const std::string& ns) const {
            return tree && library->RootCount() > 3 && library->DefinedBefore(ns, library->RootCount() - 3);
        }

    private:
        uint32_t patchRevision = 0; // of the plugin files in the last rebuild
        TexturePack& texturePack;
        struct Prepared;
        static std::unique_ptr<Prepared> Prepare(std::string data, std::string vanilla,
                                                 std::vector<std::string> server, uint32_t generation,
                                                 uint64_t textureGeneration, int slot, bool prefetch);
        bool Publish(std::unique_ptr<Prepared> ready);
        bool Rebuild();
        bool PollRebuild();
        void WriteDefaults();

        UiBackend backend;
        std::unique_ptr<UiLibrary> library = std::make_unique<UiLibrary>();
        std::future<std::unique_ptr<Prepared>> rebuildJob;
        int packUiSlot = 0;
        std::vector<std::string> chatVisibilityExpressions;
        std::shared_ptr<const Node> hudChatRows, openChatRows;
        std::vector<std::string> builtPackDirs;
        bool builtPackDirsKnown = false;
        std::unique_ptr<Node> tree;
        // The previous HUD evaluation; unchanged controls are reused instead of rebuilt each tick.
        EvaluationCache evalCache;
        LayoutWork layoutWork;
        SceneEmitter emitter;
        std::vector<TouchSlotButton> slotButtons;
        std::unique_ptr<Node> crosshairTree;
        SceneEmitter cursorEmitter;
        bool cursorStale = true;
        void RecordCursorRect() const;
        // Packs move the crosshair from its own screen into the HUD, or leave it out to draw another.
        std::optional<glm::vec2> screenCursor, hudCursor;
        HudState state;
        HudData data{state};
        UiServices services;
        AnimHost animHost;
        std::unordered_map<std::string, json::Value> animCache;
        FactoryTemplates factoryTemplates;
        double lastAnimEval = 0, nextMotion = 0;
        std::string dataDir, vanillaRoot;
        uint64_t lastSignature = 0;
        // What the last emitted scene was made from: an evaluation whose layout digest and HUD
        // state are the same emits the same scene, so the previous draw data is kept.
        uint64_t lastEmitDigest = 0, lastEmitSignature = 0;
        HudSignatures lastIncoming;
        uint32_t lastItemNameSerial = 0;
        int scale = 1;
        float unit = 1.0f, exactScale = 0.0f;
        float guiW = 0, guiH = 0;
        int lastFbW = 0, lastFbH = 0;
        double sinceCheck = 0;
        std::future<bool> changeProbe;
        bool probeLaunched = false;
        size_t rebuilds = 0;
        bool reloadRequested = false;

        uint64_t publishedTextureGeneration = 0;
        uint32_t serverPackGeneration = 0;
        double serverPacksChangedAt = -1.0;
        bool dumped = false;
        uint64_t fontVersion = 0;
        uint64_t filterVersion = 0;
    };
}
