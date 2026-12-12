#pragma once
#include "client/screen/OverlayScreen.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/screen/Frame.hpp"
#include "client/screen/screens/inventory/ChestScreen.hpp"
#include "client/screen/screens/inventory/InventoryView.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include <chrono>
#include <set>
#include <string>
#include <vector>

namespace perlin::screen {
    struct CreativeState {
        int tab = 0;
        bool dollVisible = false;
        float scroll = 0.0f;
        bool dragging = false;
        float dragOffset = 7.5f;
        std::string search, signature;
        std::set<size_t> expandedGroups;
    };

    struct InventoryScreen : OverlayScreen {
        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        InventoryScreen(Id id, Traits traits, const Host& host) : OverlayScreen(id, traits), host(host) {}
        Claim Update(Frame& frame) override;
        void Open(TimePoint now);
        void ApplyServerOptions(GameSession& live);

        CreativeState creative;
        bool wantsKeyboard = false;
        bool rightDown = false, middleDown = false, previewOpened = false, bookInit = false;
        float mouseX = 0, mouseY = 0;
        int hoverAddr = -1, picked = -1, hover = -1;
        std::string hoverId;
        bool workbench = false, book = false, horse = false, chest = false;
        bool recipeFilter = false;
        std::chrono::steady_clock::time_point mountAsk;
        int dragButton = 0;
        std::vector<int> dragSlots;
        int bookPage = 0;
        int menuPage = 0;
        std::vector<GameSession::RecipeEntry> recipeAll;
        std::chrono::steady_clock::time_point recipeAt;
        float panel[4] = {};
        bool jsonPanel = false, closeClicked = false;
        std::string chestScreen, chestProblem;
        ui::ChestUi chestUi;

    private:
        void UpdateInventory(ui::Hud& hud, GameSession* live, int fbW, int fbH);
        void UpdateCreative(ui::Hud& hud, GameSession* live, int fbW, int fbH);
        void UpdateJavaCreative(ui::Hud& hud, GameSession& live, int fbW, int fbH);
        bool JavaCreativeKey(GameSession& live, const InputManager::Typed& t);
        // GuiContainerCreative.selectedTabIndex is static: it survives closing the screen.
        int javaTab = 0;
        float javaScroll = 0.0f;
        bool javaScrollDrag = false;
        TimePoint javaOpenedFor{};
        std::string javaSignature;
        std::vector<int> javaShown;
        int javaLoadedTab = -1;
        std::vector<GameSession::ItemStackInfo> javaTabItems;
        std::array<GameSession::ItemStackInfo, 12> javaTabIcons;

        const Host& host;
        TimePoint lastWarm{};
        GameSession::CreativeCatalog creativeCatalog;
        uint32_t creativeCatalogVersion = ~0u;
        GameSession* creativeCatalogSession = nullptr;
        GameSession* optionsSession = nullptr;
        uint64_t optionsSerialSeen = 0;
        bool optionsWorkbench = false;
    };
}
