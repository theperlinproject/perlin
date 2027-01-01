#include "client/screen/screens/inventory/InventoryEdition.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"

#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "client/screen/screens/inventory/windows/InventoryWindow.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "util/Env.hpp"
#include "util/FileIo.hpp"
#include "util/Json.hpp"

#include <algorithm>
#include <cstdlib>
#include <ranges>

namespace perlin::screen {
    namespace {
        using namespace std::chrono_literals;
        constexpr int smallChestRows = 3, largeChestRows = 6;

        template <class From, class To> void Convert(const From& from, To& to) {
            std::ranges::transform(from, std::ranges::begin(to), ToHudItem);
        }

        std::string ChestTitle(const std::string& key, int rows) {
            return i18n::Tr(rows == largeChestRows && key == "container.chest" ? "container.chestDouble"
                                                                               : key);
        }

        void ReadChest(ui::InventoryView& view, const session::InventoryView& inventory) {
            view.window = &ui::chestWindow;
            view.chestRows = inventory.chestFitRows      ? std::clamp((inventory.chestSlots + 8) / 9, 1, 6)
                             : inventory.chestSlots > 27 ? largeChestRows
                                                         : smallChestRows;
            const auto slots = static_cast<size_t>(std::max(0, inventory.chestSlots));
            view.chestItems.resize(std::min(slots, inventory.chest.size()));
            Convert(inventory.chest | std::views::take(view.chestItems.size()), view.chestItems);
            view.title = inventory.chestCustomName.empty() ? ChestTitle(inventory.chestTitle, view.chestRows)
                                                           : inventory.chestCustomName;
        }

        void ReadFurnace(ui::InventoryView& view, const session::InventoryView& inventory,
                         GameSession& live) {
            struct Kind {
                const ui::InventoryWindow* window;
                const char* title;
            };
            static const Kind kinds[] = {{&ui::furnaceWindow, "container.furnace"},
                                         {&ui::blastFurnaceWindow, "container.blast_furnace"},
                                         {&ui::smokerWindow, "container.smoker"}};
            const Kind& kind = kinds[inventory.furnaceKind == 1 || inventory.furnaceKind == 2
                                         ? static_cast<size_t>(inventory.furnaceKind)
                                         : 0];
            view.window = kind.window;
            view.title = i18n::Tr(kind.title);
            view.chestItems.resize(3);
            Convert(inventory.chest | std::views::take(3), view.chestItems);
            const auto progress = live.Inventory().Furnace();
            view.furnace = {progress.cook, progress.burn};
        }

        void ReadSmithing(ui::InventoryView& view, const session::InventoryView& inventory) {
            view.window = &ui::smithingWindow;
            view.title = i18n::Tr("container.smithing_table.upgrade");
            view.chestItems.resize(inventory::kSmithingSlots);
            Convert(inventory.chest | std::views::take(view.chestItems.size()), view.chestItems);
        }

        void ReadBeacon(ui::InventoryView& view, const session::InventoryView& inventory) {
            view.window = &ui::beaconWindow;
            view.chestItems.resize(1);
            Convert(inventory.chest | std::views::take(view.chestItems.size()), view.chestItems);
            const auto& chosen = inventory.beacon;
            view.java.beacon = java::BeaconButtons(chosen.layers, chosen.primary, chosen.secondary);
            view.java.beaconConfirm = chosen.primary > 0 && !view.chestItems.front().Empty();
        }

        void ReadSession(ui::InventoryView& view, const session::InventoryView& inventory, GameSession& live,
                         const ui::InventoryWindow& player) {
            Convert(inventory.hotbar, view.slots);
            std::ranges::transform(inventory.main, view.slots.begin() + inventory::kHotbarCount, ToHudItem);
            Convert(inventory.armor, view.armor);
            Convert(inventory.craft, view.craft);
            Convert(inventory.work, view.work);
            Convert(inventory.horse, view.horseItems);
            view.horseChest = inventory.horseChestSlots;
            view.offhand = ToHudItem(inventory.offhand);
            view.output = ToHudItem(inventory.output);
            view.cursor = ToHudItem(inventory.cursor);
            view.virtualContainer = inventory.virtualContainer;
            if (inventory.furnaceKind >= 0)
                ReadFurnace(view, inventory, live);
            else if (inventory.smithingOpen)
                ReadSmithing(view, inventory);
            else if (inventory.beaconOpen)
                ReadBeacon(view, inventory);
            else if (inventory.chestOpen)
                ReadChest(view, inventory);
            else if (inventory.horseOpen)
                view.window = &ui::horseWindow;
            else
                view.window = live.Carried().window.workbenchOpen ? &ui::workbenchWindow : &player;
        }

        class BedrockInventory : public InventoryEdition {
        public:
            CreativePage& Creative(InventoryScreen& screen) const override {
                return screen.creative;
            }
            void Read(ui::InventoryView& view, GameSession* live, const Host&) const override {
                const auto& inventory = live->Carried().inventory;
                ReadSession(view, inventory, *live, ui::playerWindow);
                // Bedrock opens entity-owned containers in small_chest_screen whatever their size.
                const bool smallScreen = inventory.chestFitRows || inventory.virtualContainer ||
                                         inventory.chestSlots > inventory::kChestCount;
                view.chestScreen =
                    ui::ChestScreenName(inventory.chestFitRows ? "container.chest" : inventory.chestTitle,
                                        smallScreen ? smallChestRows : view.chestRows);
            }
            std::vector<session::RecipeEntry> Recipes(GameSession* live, int grid) const override {
                return live->GetRecipes(grid);
            }
            std::chrono::milliseconds OpeningDelay() const override {
                return 150ms;
            }
            bool RestartsForNewWindow() const override {
                return true;
            }
            bool HandlesEveryPress(const ui::InventoryView& view) const override {
                return view.window == &ui::chestWindow;
            }
            bool HasPackLayouts() const override {
                return true;
            }
            std::string PackScreen(const ui::InventoryView& view, const ui::ChestUi& packs) const override {
                constexpr const char* virtualContainer = "virtual_container.virtual_container_screen";
                if (view.virtualContainer && packs.CanBuild(virtualContainer))
                    return virtualContainer;
                return view.window->PackScreen(view);
            }
        };

        class JavaInventory : public InventoryEdition {
        public:
            JavaInventory(const ui::InventoryWindow& player, const ui::InventoryWindow& brewing)
                : player(player), brewing(brewing) {}

            CreativePage& Creative(InventoryScreen& screen) const override {
                return screen.javaCreative;
            }
            void Read(ui::InventoryView& view, GameSession* live, const Host&) const override {
                ReadSession(view, live->Carried().inventory, *live, player);
                view.javaTooltips = true;
                auto state = java::Of(*live).javaScreens.Snapshot();
                if (const auto* window = WindowOf(static_cast<java::WindowKind>(state.kind))) {
                    view.window = window;
                    view.java = std::move(state);
                }
            }
            std::vector<session::RecipeEntry> Recipes(GameSession* live, int grid) const override {
                return live->GetRecipes(grid);
            }
            std::chrono::milliseconds OpeningDelay() const override {
                return 0ms;
            }
            bool RestartsForNewWindow() const override {
                return false;
            }
            bool HandlesEveryPress(const ui::InventoryView&) const override {
                return false;
            }
            bool HasPackLayouts() const override {
                return false;
            }
            std::string PackScreen(const ui::InventoryView&, const ui::ChestUi&) const override {
                return {};
            }

        private:
            const ui::InventoryWindow* WindowOf(java::WindowKind kind) const {
                switch (kind) {
                case java::WindowKind::Hopper:
                    return &ui::hopperWindow;
                case java::WindowKind::Dispenser:
                    return &ui::dispenserWindow;
                case java::WindowKind::Brewing:
                    return &brewing;
                case java::WindowKind::Enchanting:
                    return &ui::enchantingWindow;
                case java::WindowKind::Anvil:
                    return &ui::anvilWindow;
                case java::WindowKind::Beacon:
                    return &ui::beaconWindow;
                case java::WindowKind::Villager:
                    return &ui::villagerWindow;
                case java::WindowKind::Horse:
                    return &ui::javaHorseWindow;
                default:
                    return ui::WorkstationWindow(kind);
                }
            }

            const ui::InventoryWindow& player;
            const ui::InventoryWindow& brewing;
        };

        class Java1201Inventory final : public JavaInventory {
        public:
            using JavaInventory::JavaInventory;

            void ReadRecipePreview(ui::InventoryView& view, GameSession& live,
                                   std::chrono::milliseconds open) const override {
                const auto items =
                    java::Of(live).javaScreens.RecipePreview(static_cast<size_t>(open / 1500ms));
                Convert(items | std::views::take(view.recipePreview.size()), view.recipePreview);
            }
            void RecipeBookToggled(GameSession& live, bool open) const override {
                java::Of(live).javaScreens.SetRecipeBookOpen(open);
            }
        };

        // The sample inventory of the preview options, without a session.
        class PreviewInventory final : public BedrockInventory {
        public:
            void Read(ui::InventoryView& view, GameSession*, const Host& host) const override {
                Fill(view.slots, host.hudState.hotbar);
                Fill(view.armor, host.hudState.armorItems);
                view.slots[9] = Item("minecraft:cobblestone", 64);
                view.slots[10] = Item("minecraft:oak_planks", 12);
                view.slots[20] = Item("minecraft:diamond", 3);
                if (PERLIN_ENV("PERLIN_PREVIEW_WORKBENCH"))
                    view.window = &ui::workbenchWindow;
                if (const char* smithing = PERLIN_ENV("PERLIN_PREVIEW_SMITHING")) {
                    ShowSmithing(view, std::atoi(smithing));
                    return;
                }
                const char* chest = PERLIN_ENV("PERLIN_PREVIEW_CHEST");
                if (!chest || (std::string_view(chest).ends_with(".json") && ReadFile(chest, view)))
                    return;
                static constexpr const char* loot[] = {"minecraft:iron_ingot", "minecraft:bread",
                                                       "minecraft:diamond_sword", "minecraft:oak_log",
                                                       "minecraft:gold_ingot"};
                view.window = &ui::chestWindow;
                view.chestRows = std::atoi(chest) > 27 ? largeChestRows : smallChestRows;
                view.chestItems.resize(static_cast<size_t>(view.chestRows) * 9);
                for (size_t i = 0; i < view.chestItems.size(); i += 4)
                    view.chestItems[i] =
                        Item(loot[i / 4 % std::size(loot)], i % 3 == 0 ? 1 : 16 + static_cast<int>(i));
                view.title = ChestTitle("container.chest", view.chestRows);
                view.chestScreen = ui::ChestScreenName("container.chest", view.chestRows);
            }
            std::vector<session::RecipeEntry> Recipes(GameSession*, int) const override {
                static constexpr const char* names[] = {"minecraft:oak_planks",     "minecraft:stick",
                                                        "minecraft:crafting_table", "minecraft:torch",
                                                        "minecraft:wooden_pickaxe", "minecraft:chest",
                                                        "minecraft:furnace",        "minecraft:bread"};
                std::vector<session::RecipeEntry> recipes(26);
                for (int i = 0; i < static_cast<int>(recipes.size()); ++i) {
                    auto& recipe = recipes[static_cast<size_t>(i)];
                    recipe.index = i;
                    recipe.craftable = i % 3 != 0;
                    recipe.out.name = names[static_cast<size_t>(i) % std::size(names)];
                    recipe.out.count = i % 5 == 0 ? 4 : 1;
                }
                return recipes;
            }

        private:
            // 0: an empty table, 1: a trim, 2: an upgrade, 3: pieces that do not fit together.
            static void ShowSmithing(ui::InventoryView& view, int kind) {
                view.window = &ui::smithingWindow;
                view.title = i18n::Tr("container.smithing_table.upgrade");
                view.chestItems.resize(inventory::kSmithingSlots);
                if (kind == 0)
                    return;
                const bool upgrade = kind == 2;
                view.chestItems[inventory::kSmithingTemplate] =
                    Item(upgrade ? "minecraft:netherite_upgrade_smithing_template"
                                 : "minecraft:coast_armor_trim_smithing_template",
                         1);
                view.chestItems[inventory::kSmithingBase] = Item("minecraft:diamond_chestplate", 1);
                view.chestItems[inventory::kSmithingAddition] =
                    Item(upgrade ? "minecraft:netherite_ingot" : "minecraft:gold_ingot", 1);
                if (kind == 3)
                    return;
                view.output =
                    Item(upgrade ? "minecraft:netherite_chestplate" : "minecraft:diamond_chestplate", 1);
                if (!upgrade)
                    view.output.trim = {"gold", "coast"};
            }
            // A container of a server, to look at the screens that its resource pack draws:
            // {"title": "...", "slots": 54, "items": {"6": {"id": "...", "name": "...", "lore": ["..."]}}}
            static bool ReadFile(const char* path, ui::InventoryView& view) {
                json::Value root;
                std::string contents, error;
                if (!file::Read(path, contents) || !json::Value::Parse(contents, root, error) ||
                    !root.IsObject())
                    return false;
                const auto text = [](const json::Value& object, const char* key, const char* fallback) {
                    const auto* value = object.Find(key);
                    return value ? value->StringOr(fallback) : std::string(fallback);
                };
                const auto* slots = root.Find("slots");
                view.window = &ui::chestWindow;
                view.chestItems.resize(std::clamp<size_t>(slots ? static_cast<size_t>(slots->NumberOr()) : 27,
                                                          1, size_t{inventory::kMaxContainerSlots}));
                view.chestRows = view.chestItems.size() > 27 ? largeChestRows : smallChestRows;
                view.title = text(root, "title", "");
                // The game opens the menus of servers in this screen, whatever their size.
                view.chestScreen = ui::ChestScreenName("container.chest", smallChestRows);
                const auto* items = root.Find("items");
                for (size_t i = 0; items && i < view.chestItems.size(); ++i) {
                    const auto* entry = items->Find(std::to_string(i));
                    if (!entry)
                        continue;
                    auto& item = view.chestItems[i];
                    item = Item(text(*entry, "id", "minecraft:paper").c_str(), 1);
                    item.customName = text(*entry, "name", "");
                    if (const auto* lore = entry->Find("lore"))
                        for (const auto& line : lore->ArrayOrEmpty())
                            item.lore.push_back(line.StringOr(""));
                }
                return true;
            }
            static ui::HudItem Item(const char* name, int count) {
                ui::HudItem item;
                item.name = name;
                item.count = count;
                return item;
            }
            template <class From, class To> static void Fill(To& to, const From& from) {
                std::ranges::copy(from, to.begin());
            }
        };
    }

    const InventoryEdition& InventoryEditionOf(const GameSession* live) {
        static const PreviewInventory preview;
        static const BedrockInventory bedrock;
        static const JavaInventory java189{ui::playerWindowWithoutOffhand, ui::brewingWindowWithoutFuel};
        static const JavaInventory java1122{ui::playerWindow, ui::brewingWindow};
        static const Java1201Inventory java1201{ui::playerWindow, ui::brewingWindow};
        if (!live)
            return preview;
        if (live->gameEdition() == SessionEdition::Bedrock)
            return bedrock;
        switch (static_cast<java::Version>(live->Connection().Protocol())) {
        case java::Version::Release1122:
            return java1122;
        case java::Version::Release1201:
            return java1201;
        default:
            return java189;
        }
    }
}
