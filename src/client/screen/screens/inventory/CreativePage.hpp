#pragma once
#include "client/screen/screens/inventory/CreativeScreen.hpp"
#include "client/screen/screens/inventory/InventoryPointer.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/CreativeClick.hpp"

#include <array>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perlin::screen {
    // The item tabs that replace the player's window in creative mode.
    class CreativePage {
    public:
        virtual ~CreativePage() = default;

        virtual void Open() {}
        virtual bool Searching() const = 0;
        // Whether the current tab has room for the player's model.
        virtual bool ShowsPlayer() const = 0;
        // Whether the key was used up by the item under the pointer.
        virtual bool Key(const InputManager::Typed&, const ui::InventoryView&, GameSession*, const Host&) {
            return false;
        }
        virtual void Update(InventoryFrame& frame, const ui::InventoryView& inventory,
                            InventoryPointer& pointer) = 0;

        std::string search;
        // Whether the search box was tapped last. Phones show their keyboard only then.
        bool typing = false;

    protected:
        // The pointer counts from the corner of the panel, which both editions share.
        static bool InSearchBox(float x, float y) {
            return x >= 80.0f && x < 172.0f && y >= 3.0f && y < 17.0f;
        }
    };

    class BedrockCreative final : public CreativePage {
    public:
        bool Searching() const override {
            return tab == ui::kCreativeSearchTab;
        }
        bool ShowsPlayer() const override {
            return tab == ui::kCreativeSurvivalTab;
        }
        void Open() override {
            typing = false;
            drawn.reset();
            listed.reset();
            filled.clear();
            thumbGrip.reset();
        }
        void Update(InventoryFrame& frame, const ui::InventoryView& inventory,
                    InventoryPointer& pointer) override;
        void SelectTab(int selected) {
            tab = selected;
            scroll = 0.0f;
        }

        int tab = 0;
        std::set<size_t> expandedGroups;

    private:
        struct Page;
        // The next tab that there is, in the direction of the gamepad's shoulder button.
        void StepTab(const Page& page, int by);
        // What the shown cells were chosen by.
        struct Listing {
            int tab;
            std::set<size_t> expanded;
            std::string needle;
            uint64_t language;
            bool operator==(const Listing&) const = default;
        };
        void ReadCatalog(const GameSession* live);
        void ListCells();
        const std::string& CellName(size_t cell);
        Page Layout(InventoryFrame& frame, ui::CreativeView& view);
        void Press(InventoryFrame& frame, const Page& page, const ui::HudItem& cursor,
                   InventoryPointer& pointer);
        void PressMiddle(InventoryFrame& frame, const Page& page, const ui::HudItem& cursor,
                         const InventoryPointer& pointer);
        void Drag(InventoryFrame& frame, InventoryPointer& pointer);

        float scroll = 0.0f;
        std::optional<float> thumbGrip;  // where the pointer holds the scroll thumb
        std::vector<ui::SlotRef> filled; // by the middle button
        session::CreativeCatalog catalog;
        uint32_t catalogVersion = 0;
        const GameSession* catalogSession = nullptr;
        std::optional<Listing> listed;
        std::vector<perlin::creative::Cell> cells;
        std::vector<std::string> cellNames; // of the cells that were visible
        std::optional<Drawn<ui::CreativeView>> drawn;
    };

    class JavaCreative final : public CreativePage {
    public:
        void Open() override {
            typing = false;
            opened = false;
            hover = {};
        }
        bool Searching() const override {
            return tab == java::creative::kSearchTab;
        }
        bool ShowsPlayer() const override {
            return false;
        }
        bool Key(const InputManager::Typed& typed, const ui::InventoryView& inventory, GameSession* live,
                 const Host& host) override;
        void Update(InventoryFrame& frame, const ui::InventoryView& inventory,
                    InventoryPointer& pointer) override;

    private:
        struct Target {
            java::creative::TargetKind kind = java::creative::Panel;
            int index = 0;
        };
        Target TargetOf(const ui::SceneHit& hit, bool outside) const;
        bool Scrollable() const;
        int FirstRow() const;
        void OpenTab(GameSession& live);
        void ShowTab(int next);
        void Press(InventoryFrame& frame, glm::ivec2 panel, const Target& target, bool cursorEmpty);
        void Drag(InventoryFrame& frame, const Target& target);
        void Click(GameSession& live, const Target& target, int button, bool shift) const;

        int tab = 0; // survives closing the screen
        float scroll = 0.0f;
        bool draggingThumb = false;
        bool opened = false;
        std::optional<int> loadedTab;
        std::vector<int> shown; // indices of the tab's items that match the search
        std::string shownNeedle;
        std::vector<session::ItemStackInfo> items;
        std::array<session::ItemStackInfo, java::creative::kTabCount> icons;
        ui::SceneHit hover;
        std::optional<int> dragButton;
        std::vector<int> dragSlots;
        std::optional<Drawn<ui::JavaCreativeView>> drawn;
    };
}
