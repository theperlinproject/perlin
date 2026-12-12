#pragma once

#include "network/java/JavaSlot.hpp"
#include "network/java/JavaWorldEvents.hpp"

#include <array>
#include <map>
#include <set>
#include <unordered_map>

namespace perlin::physics::java189 {
    struct MiningConditions;
}

namespace perlin::java {
    enum class WindowKind;
    struct Inventory;
}

namespace perlin::java::v763 {
    struct ItemDetails {
        SlotDetails display;
        int damage = 0;
        int map = -1;
        int tags = 0;
        bool enchanted = false;
        bool charged = false;
        std::string instrument;
    };

    ItemDetails DescribeItem(const Slot& slot);

    std::string SlotName(const Slot& stack);

    struct UseContext {
        int hunger = 20;
        bool invulnerable = false;
        bool creative = false;
        bool arrows = false;
        bool heldRocket = false;
        bool wet = false;
        bool gliding = false;
    };

    enum class UseResult { Pass, Start, Consume, Swing, Throw };

    int UseDuration(std::string_view name, const std::vector<std::pair<int, int>>& enchantments);
    UseResult UseInAir(std::string_view name, const ItemDetails& details, const UseContext& context);

    struct AttackCooldown {
        double speed = 4.0;
        uint64_t ticks = 0;
        int item = -1;
        int variant = 0;

        void Tick(const Slot& held);
    };

    struct Recipe {
        std::string id;
        std::string type;
        std::string group;
        uint32_t category = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<std::vector<Slot>> ingredients;
        Slot result;
        float experience = 0;
        uint32_t duration = 0;
        bool notification = false;

        bool Fits(unsigned side) const;
        std::array<Slot, 10> Preview(unsigned side, size_t cycle) const;
        bool Craftable(std::span<const Slot> stacks) const;
    };

    struct TrimRegistry;

    void TakeCraftingResult(Inventory& inventory, const Slot& output);

    struct RecipeBook {
        std::vector<Recipe> recipes;
        std::set<std::string> unlocked;
        std::set<std::string> highlighted;
        std::array<uint8_t, 8> settings{};
        std::string ghost;

        Slot SpecialResult(std::span<const Slot> grid, bool expandableMap = false) const;
        Slot SmithingResult(std::span<const Slot> inputs, const TrimRegistry& trims,
                            std::span<const uint32_t> trimmable) const;
        bool Replace(Reader& in);
        bool Update(Reader& in);
    };

    struct CommandNode {
        std::string name;
        std::string parser;
        std::string suggestions;
        std::vector<uint32_t> children;
        int32_t redirect = -1;
        uint8_t flags = 0;
        uint32_t mode = 0;
    };

    struct Commands {
        std::vector<CommandNode> nodes;
        uint32_t root = 0;

        bool Read(Reader& in);
        std::pair<std::string, std::string> SignedArgument(std::string_view command) const;
    };

    enum class AdvancementFrame { Task, Challenge, Goal };

    struct AdvancementNotice {
        AdvancementFrame frame = AdvancementFrame::Task;
        std::string title;
    };

    struct AdvancementNode {
        int parent = -1;
        float x = 0;
        float y = 0;
        AdvancementFrame frame = AdvancementFrame::Task;
        std::string title;
        std::string description;
        std::string icon;
        size_t completed = 0;
        size_t total = 0;
    };

    struct AdvancementTree {
        std::vector<std::pair<std::string, std::string>> tabs;
        size_t selected = 0;
        std::vector<AdvancementNode> nodes;
    };

    struct Advancement {
        std::string parent;
        std::string title;
        std::string description;
        std::vector<std::vector<std::string>> requirements;
        std::map<std::string, int64_t> progress;
        std::string icon;
        AdvancementFrame frame = AdvancementFrame::Task;
        float x = 0;
        float y = 0;
        bool toast = false;
        bool hidden = false;
        size_t CompletedGroups() const;
        bool Complete() const;
    };

    using Tags = std::map<std::string, std::map<std::string, std::vector<uint32_t>>>;

    int HornInstrument(std::string_view instrument, const Tags& tags);
    std::string_view BrushSound(std::string_view block, uint64_t elapsed);

    struct MenuChoice {
        std::string id;
        std::string label;
    };

    struct MenuControls {
        std::vector<MenuChoice> choices;
        std::string page;
        int pages = 0;
        bool mayTakeBook = false;
    };

    bool AcceptsMenuItem(WindowKind kind, int slot, const Slot& stack, const RecipeBook& book);
    MenuControls ReadMenuControls(const Inventory& inventory, const RecipeBook& book, const Tags& tags,
                                  bool mayBuild);
    void SelectMenuChoice(Inventory& inventory, const RecipeBook& book, int button, std::string_view choice);
    bool WriteMenuButton(Writer& out, const Inventory& inventory, const MenuControls& controls, int button,
                         std::string_view choice);

    struct PlayState {
        Commands commands;
        RecipeBook book;
        Tags tags;
        std::map<std::string, Advancement> advancements;
        std::string advancementTab;
        std::set<std::string> features;
        std::set<std::string> completions;
        int32_t centerX = 0;
        int32_t centerZ = 0;
        uint32_t simulationDistance = 0;
        bool inCombat = false;
        uint32_t combatDuration = 0;

        bool ReadTags(Reader& in);
        bool ReadAdvancements(Reader& in, std::vector<AdvancementNotice>* notices = nullptr);
        AdvancementTree BuildAdvancementTree() const;
        bool WriteAdvancementTab(Writer& out, bool open) const;
    };

    bool ReadParticleOptions(Reader& in, uint32_t type, ParticleBurst& burst, uint32_t& blockState);
    float MiningProgress(uint16_t state, const Tags& tags, const physics::java189::MiningConditions& input);
    bool ReadParticle(Reader& in, ParticleBurst& burst, uint32_t& blockState);
    bool ReadStatistics(Reader& in, std::map<std::string, int32_t>& stats);
    bool ReadNames(Reader& in, std::set<std::string>& names);
    std::string_view BlockType(uint32_t id);
    std::string_view ParticleName(uint32_t id);
    std::string_view ArgumentName(uint32_t id);
}
