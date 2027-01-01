#pragma once
#include "client/systems/hud/HudState.hpp"
#include "client/screen/screens/inventory/InventoryView.hpp"
#include "client/ui/JsonUi.hpp"
#include "client/ui/PackWidgets.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/ui/UiAnimation.hpp"

#include <atomic>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::ui {
    class UiAssets;

    class ChestUi {
    public:
        explicit ChestUi(UiAssets& assets);
        ~ChestUi();
        void Reset();
        void ResetInteraction();
        // Selects a tab, flips a toggle or starts typing in a text box of the pack's screen.
        bool PressWidget(std::string_view command);
        bool Editing() const {
            return widgets.editing();
        }
        std::string& EditedText() {
            return widgets.editedText();
        }
        size_t EditLimit() const {
            return widgets.editLimit();
        }
        // Shows a change to EditedText in the pack's screen.
        void ApplyEdit() {
            widgets.applyEdit();
            ShowWidgets();
        }
        // The wheel turns the list under the pointer, or the longest one.
        void Scroll(float delta, float x, float y);
        bool ScrollPointer(float x, float y, bool pressed, bool down);
        unsigned InteractionRevision() const;
        void Warm(const std::vector<std::string>& packDirs);
        // Lays out one common chest per call before it is needed. The first layout of a pack's
        // screen is several times slower than updating it.
        void Prewarm(int guiW, int guiH);
        bool Ready() const {
            return state.load() == 2;
        }
        std::string_view PointerAction(const SceneHit& hit, bool secondary);
        bool AllowsSlotTransfer(const SceneHit& hit) const {
            return emitter.AllowsSlotTransfer(hit);
        }
        bool NeedsAnimationFrame(float x, float y) const {
            return emitter.PointerMoved(x, y) || animations.NeedsFrame();
        }
        void SetScreenFades(bool enabled) {
            animations.screenFades = enabled;
        }
        bool CanBuild(std::string_view screen) const;
        // Compiles the layout of a menu without stopping the game. False while that takes.
        bool Prepare(const std::string& screen, const std::string& title) {
            return SelectLayout(screen, title);
        }
        bool Build(const InventoryView& view, const std::string& screen, glm::vec2 pointer, int guiW,
                   int guiH, SceneDoc& doc, float (&panel)[4]);
        const std::string& Problem() const {
            return problem;
        }

    private:
        // A container layout with everything needed to show it again.
        struct Layout {
            std::string key;
            std::unique_ptr<Node> tree;
            EvaluationCache cache;
            AnimHost animations;
        };
        void ShowWidgets();
        void ScrollTo(const LNode& view, float offset);
        void DropLayouts();
        bool SelectLayout(const std::string& screen, const std::string& title);
        void ShowLayout(std::string wanted, Layout layout);
        void DropPendingTree();
        const LNode* Evaluate(const InventoryView& view, const std::string& screen, int guiW, int guiH);
        uint64_t ContentGeneration() const;

        // The menu as it was drawn, without cursor and tooltip. Only the slot under the pointer may differ.
        struct DrawnMenu {
            InventoryView view;
            std::string screen;
            int guiW = 0, guiH = 0;
            unsigned revision = 0;
            uint64_t generation = 0;
            SceneDoc doc;
            bool Matches(const InventoryView& next, const std::string& name, int width, int height,
                         unsigned interaction, uint64_t content) {
                if (screen != name || guiW != width || guiH != height || revision != interaction ||
                    generation != content)
                    return false;
                // Tooltip state is drawn separately. Normalize just that field in the
                // retained snapshot instead of copying all the items on every probe.
                view.hovered = next.hovered;
                return view == next;
            }
        };
        std::optional<DrawnMenu> drawnMenu;
        UiAssets& assets;
        UiLibrary library;
        std::map<std::string, std::unique_ptr<Node>> trees;
        std::unique_ptr<Node> contextualTree;
        std::string contextualKey;
        SceneEmitter emitter;
        ContainerAnimations animations;
        FactoryTemplates factoryTemplates;
        UiServices services;
        EvaluationCache evalCache;
        std::vector<Layout> recentLayouts;
        // A layout that another thread compiles. It alone uses the library meanwhile.
        std::string pendingKey;
        std::future<std::unique_ptr<Node>> pendingTree;
        size_t prewarmed = 0;
        HudState hudState;
        const InventoryView* current = nullptr;
        std::string problem, key;
        std::set<std::string> dumped;
        std::unordered_set<std::string> overriddenNamespaces;
        std::unordered_map<std::string, int> radioSelection;
        // The last evaluated screen, valid until the next evaluation or cache reset.
        const LNode* layout = nullptr;
        std::unordered_map<std::string, float> scrollOffsets; // by control path
        PackWidgets widgets;
        JsonScrollDrag scrollDrag;
        std::string draggedView;
        unsigned interactionRevision = 0;
        std::thread worker;
        std::atomic<int> state{0};
    };

    std::string ChestScreenName(const std::string& titleKey, int rows);
}
