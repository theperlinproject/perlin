#include "network/java/1.20.1/Java1201Play.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaEnchants.hpp"
#include "network/java/JavaPlayState.hpp"
#include "network/java/JavaInventory.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"
#include "world/movement/java/1.8.9/Mining.hpp"

namespace perlin::java::v763 {
    namespace {
        // Preserve the IDs used by the Java controller and the shared equipment readers.
        // Entries without a gameplay ID point directly into the tooltip display list.
        int EnchantmentId(std::string_view name) {
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);

            constexpr int display = kDisplayOnlyEnchant;
            static const std::unordered_map<std::string_view, int> ids = {
                {"protection", 0},
                {"fire_protection", 1},
                {"feather_falling", 2},
                {"blast_protection", 3},
                {"projectile_protection", 4},
                {"respiration", 5},
                {"aqua_affinity", 6},
                {"thorns", 7},
                {"depth_strider", 8},
                {"frost_walker", display + 25},
                {"binding_curse", display + 27},
                {"soul_speed", 36},
                {"swift_sneak", 37},
                {"sharpness", 16},
                {"smite", 17},
                {"bane_of_arthropods", 18},
                {"knockback", 19},
                {"fire_aspect", 20},
                {"looting", 21},
                {"sweeping", display + 41},
                {"efficiency", 32},
                {"silk_touch", 33},
                {"unbreaking", 34},
                {"fortune", 35},
                {"power", 48},
                {"punch", 49},
                {"flame", 50},
                {"infinity", 51},
                {"luck_of_the_sea", 61},
                {"lure", 62},
                {"loyalty", display + 31},
                {"impaling", display + 29},
                {"riptide", display + 30},
                {"channeling", display + 32},
                {"multishot", display + 33},
                {"quick_charge", display + 35},
                {"piercing", display + 34},
                {"mending", display + 26},
                {"vanishing_curse", display + 28},
            };

            const auto entry = ids.find(name);
            return entry == ids.end() ? -1 : entry->second;
        }

        int Integer(const json::Value& tag, std::string_view key, int fallback = 0) {
            const auto* value = tag.Find(key);
            if (!value || !value->IsNumber() || value->number < INT32_MIN || value->number > INT32_MAX)
                return fallback;

            return static_cast<int>(value->number);
        }

        struct Tool {
            std::string_view suffix;
            std::string_view tag;
        };

        struct Material {
            std::string_view name;
            int tier;
            float speed;
        };

        bool Tagged(const Tags& tags, std::string_view tag, uint32_t block) {
            const auto group = tags.find("minecraft:block");
            if (group == tags.end())
                return false;

            const auto entry = group->second.find(std::string(tag));
            return entry != group->second.end() &&
                   std::ranges::find(entry->second, block) != entry->second.end();
        }
    }

    ItemDetails DescribeItem(const Slot& slot) {
        ItemDetails item;
        if (slot.encoded.size() <= 5)
            return item;

        Reader in{std::span<const uint8_t>(slot.encoded).subspan(5)};
        json::Value root;
        if (!ReadJavaNbt(in, root) || !root.IsObject())
            return item;

        if (const auto* instrument = root.Find("instrument"); instrument && instrument->IsString())
            item.instrument = instrument->string;

        item.damage = std::max(0, Integer(root, "Damage"));
        item.charged = Integer(root, "Charged") != 0;
        item.map = Integer(root, "map", -1);
        item.tags = static_cast<int>(root.object.size());

        auto& details = item.display;
        if (const auto* display = root.Find("display")) {
            details.color = Integer(*display, "color", -1);
            if (const auto* name = display->Find("Name"); name && name->IsString())
                details.name = ChatText(name->string);

            if (const auto* lore = display->Find("Lore"); lore && lore->IsArray()) {
                for (const auto& line : lore->array) {
                    if (line.IsString() && details.lore.size() < 256)
                        details.lore.push_back(ChatText(line.string));
                }
            }
        }

        if (const auto* blocks = root.Find("CanDestroy"); blocks && blocks->IsArray()) {
            for (const auto& block : blocks->array) {
                if (block.IsString() && details.canDestroy.size() < 256)
                    details.canDestroy.push_back(block.string);
            }
        }

        const auto* enchants = root.Find(slot.id == 403 ? "StoredEnchantments" : "Enchantments");
        if (!enchants || !enchants->IsArray())
            return item;

        item.enchanted = !enchants->array.empty();
        for (const auto& enchant : enchants->array) {
            const auto* name = enchant.Find("id");
            if (!name || !name->IsString())
                continue;

            const int id = EnchantmentId(name->string);
            const int level = std::clamp(Integer(enchant, "lvl"), 0, 255);
            if (id >= 0 && level > 0 && details.enchants.size() < 256)
                details.enchants.emplace_back(id, level);
        }

        return item;
    }

    std::string SlotName(const Slot& stack) {
        if (stack.id >= 4096)
            return std::string(ItemName(stack.id - 4096));

        return java::ItemName(stack.id, stack.damage);
    }

    int HornInstrument(std::string_view instrument, const Tags& tags) {
        constexpr std::string_view variants[] = {
            "ponder_goat_horn", "sing_goat_horn", "seek_goat_horn",  "feel_goat_horn",
            "admire_goat_horn", "call_goat_horn", "yearn_goat_horn", "dream_goat_horn",
        };

        if (instrument.empty()) {
            const auto group = tags.find("minecraft:instrument");
            if (group == tags.end())
                return 0;

            const auto horns = group->second.find("minecraft:goat_horns");
            if (horns == group->second.end() || horns->second.empty())
                return -1;

            const auto first = horns->second.front();
            return first < std::size(variants) ? static_cast<int>(first) : -1;
        }

        if (instrument.starts_with("minecraft:"))
            instrument.remove_prefix(10);

        const auto found = std::ranges::find(variants, instrument);
        return found == std::end(variants) ? -1 : static_cast<int>(found - variants);
    }

    std::string_view BrushSound(std::string_view block, uint64_t elapsed) {
        if (elapsed % 10 != 4)
            return {};

        if (block == "minecraft:suspicious_sand")
            return "item.brush.brushing.sand";

        if (block == "minecraft:suspicious_gravel")
            return "item.brush.brushing.gravel";

        return "item.brush.brushing.generic";
    }

    int UseDuration(std::string_view name, const std::vector<std::pair<int, int>>& enchantments) {
        const auto* item = ItemProperties(ItemId(name));
        if (!item)
            return 0;

        // A bare stack in the headless registry has no bound instrument tag.
        if (name == "minecraft:goat_horn")
            return 140;

        const auto ticks = static_cast<int>(item->useTicks);
        if (name == "minecraft:crossbow") {
            for (const auto& [id, level] : enchantments) {
                if (id == EnchantmentId("quick_charge"))
                    return ticks - level * 5;
            }
        }

        return ticks;
    }

    UseResult UseInAir(std::string_view name, const ItemDetails& details, const UseContext& context) {
        const auto* item = ItemProperties(ItemId(name));
        if (!item)
            return UseResult::Pass;

        if (name == "minecraft:goat_horn")
            return HornInstrument(details.instrument, {}) >= 0 ? UseResult::Start : UseResult::Pass;

        // These drinks enter the use animation even when the food bar is full.
        if (name == "minecraft:honey_bottle" || name == "minecraft:milk_bucket" ||
            name == "minecraft:potion" || name == "minecraft:shield" || name == "minecraft:spyglass")
            return UseResult::Start;

        if (item->edible) {
            if (context.invulnerable || (!item->alwaysEdible && context.hunger >= 20))
                return UseResult::Pass;

            return UseResult::Start;
        }

        if (name == "minecraft:bow" || name == "minecraft:crossbow") {
            if (name == "minecraft:crossbow") {
                if (details.charged)
                    return UseResult::Consume;

                if (context.heldRocket)
                    return UseResult::Start;
            }

            return context.creative || context.arrows ? UseResult::Start : UseResult::Pass;
        }

        if (name == "minecraft:trident") {
            if (details.damage >= item->durability - 1)
                return UseResult::Pass;

            for (const auto& [id, level] : details.display.enchants) {
                if (id == EnchantmentId("riptide") && level > 0 && !context.wet)
                    return UseResult::Pass;
            }

            return UseResult::Start;
        }

        if (name == "minecraft:snowball" || name == "minecraft:egg" || name == "minecraft:ender_pearl" ||
            name == "minecraft:experience_bottle" || name == "minecraft:splash_potion" ||
            name == "minecraft:lingering_potion")
            return UseResult::Throw;

        if (name == "minecraft:fishing_rod" || name == "minecraft:writable_book" ||
            name == "minecraft:written_book" || (name == "minecraft:firework_rocket" && context.gliding))
            return UseResult::Swing;

        // Preserve the existing single-hand treatment until ray-based item use resolves the hit.
        if (name == "minecraft:water_bucket" || name == "minecraft:lava_bucket" ||
            name == "minecraft:ender_eye" || name.ends_with("_boat") || name.ends_with("_raft"))
            return UseResult::Consume;

        return UseResult::Pass;
    }

    float MiningProgress(uint16_t state, const Tags& tags, const physics::java189::MiningConditions& input) {
        const auto* traits = Properties(state);
        if (!traits || traits->hardness < 0)
            return 0;
        if (traits->hardness == 0)
            return 1;

        const auto block = BlockIdForState(state);
        auto item = input.item;
        if (item.starts_with("minecraft:"))
            item.remove_prefix(10);

        constexpr Tool tools[] = {
            {"pickaxe", "minecraft:mineable/pickaxe"},
            {"axe", "minecraft:mineable/axe"},
            {"shovel", "minecraft:mineable/shovel"},
            {"hoe", "minecraft:mineable/hoe"},
        };

        constexpr Material materials[] = {
            {"wooden", 0, 2}, {"golden", 0, 12}, {"stone", 1, 4},
            {"iron", 2, 6},   {"diamond", 3, 8}, {"netherite", 4, 9},
        };

        float speed = 1;
        bool harvest = !traits->requiresTool;
        const auto name = BlockName(state);
        const auto separator = item.find('_');
        if (item == "shears") {
            if (name == "minecraft:cobweb" || Tagged(tags, "minecraft:leaves", block))
                speed = 15;
            else if (Tagged(tags, "minecraft:wool", block))
                speed = 5;
            else if (name == "minecraft:vine" || name == "minecraft:glow_lichen")
                speed = 2;

            harvest |= name == "minecraft:cobweb" || name == "minecraft:redstone_wire" ||
                       name == "minecraft:tripwire";
        } else if (item.ends_with("_sword")) {
            if (name == "minecraft:cobweb") {
                speed = 15;
                harvest = true;
            } else if (Tagged(tags, "minecraft:sword_efficient", block)) {
                speed = 1.5f;
            }
        } else if (separator != std::string_view::npos) {
            const auto material = std::ranges::find(materials, item.substr(0, separator), &Material::name);
            const auto tool = std::ranges::find(tools, item.substr(separator + 1), &Tool::suffix);
            if (material != std::end(materials) && tool != std::end(tools) &&
                Tagged(tags, tool->tag, block)) {
                speed = material->speed;
                const int tier = material->tier;
                harvest |= (tier >= 3 || !Tagged(tags, "minecraft:needs_diamond_tool", block)) &&
                           (tier >= 2 || !Tagged(tags, "minecraft:needs_iron_tool", block)) &&
                           (tier >= 1 || !Tagged(tags, "minecraft:needs_stone_tool", block));
            }
        }

        if (speed > 1 && input.efficiency > 0) {
            const float level = float(input.efficiency);
            speed += level * level + 1;
        }
        if (input.haste > 0)
            speed *= 1 + 0.2f * input.haste;
        if (input.fatigue > 0) {
            constexpr float factors[] = {0.3f, 0.09f, 0.0027f, 0.00081f};
            speed *= factors[std::min(input.fatigue, 4) - 1];
        }
        if (input.headInWater && !input.aquaAffinity)
            speed /= 5;
        if (!input.onGround)
            speed /= 5;

        return speed / traits->hardness / (harvest ? 30.f : 100.f);
    }

    bool ReadParticle(Reader& in, ParticleBurst& burst, uint32_t& blockState) {
        const auto id = in.Var();
        burst = {};
        burst.longDistance = in.U8() != 0;
        for (auto& coordinate : burst.position)
            coordinate = static_cast<float>(in.F64());

        for (auto& offset : burst.offset)
            offset = in.F32();

        burst.speed = in.F32();
        burst.count = in.U32();

        return ReadParticleOptions(in, id, burst, blockState);
    }

    bool ReadParticleOptions(Reader& in, uint32_t id, ParticleBurst& burst, uint32_t& blockState) {
        const auto name = ParticleName(id);
        if (!name.starts_with("minecraft:"))
            return false;

        const auto type = name.substr(10);
        // Map wire names to effects understood by the shared Java particle renderer.
        static const std::unordered_map<std::string_view, uint32_t> effects = {
            {"explosion", 1},
            {"explosion_emitter", 2},
            {"firework", 3},
            {"bubble", 4},
            {"bubble_column_up", 4},
            {"bubble_pop", 4},
            {"splash", 5},
            {"fishing", 6},
            {"underwater", 7},
            {"crit", 9},
            {"damage_indicator", 9},
            {"enchanted_hit", 10},
            {"smoke", 11},
            {"large_smoke", 12},
            {"campfire_cosy_smoke", 12},
            {"campfire_signal_smoke", 12},
            {"effect", 13},
            {"instant_effect", 14},
            {"entity_effect", 15},
            {"ambient_entity_effect", 16},
            {"witch", 17},
            {"dripping_water", 18},
            {"falling_water", 18},
            {"dripping_lava", 19},
            {"falling_lava", 19},
            {"angry_villager", 20},
            {"happy_villager", 21},
            {"composter", 21},
            {"mycelium", 22},
            {"note", 23},
            {"portal", 24},
            {"reverse_portal", 24},
            {"enchant", 25},
            {"flame", 26},
            {"small_flame", 26},
            {"soul_fire_flame", 26},
            {"lava", 27},
            {"cloud", 29},
            {"dust", 30},
            {"dust_color_transition", 30},
            {"item_snowball", 31},
            {"item_slime", 33},
            {"heart", 34},
            {"item", 36},
            {"block", 37},
            {"block_marker", 37},
            {"falling_dust", 38},
            {"rain", 39},
            {"electric_spark", 9},
        };

        if (const auto it = effects.find(type); it != effects.end())
            burst.id = it->second;

        if (burst.IsBlock()) {
            blockState = in.Var();
            if (BlockName(blockState).empty())
                return false;
        } else if (type == "item") {
            Slot item;
            if (!ReadItem(in, item))
                return false;

            burst.extra[0] = item.id;
        } else if (burst.id == 30) {
            burst.tint = std::array{in.F32(), in.F32(), in.F32()};
            burst.scale = std::clamp(in.F32(), 0.01f, 4.f);
            if (!std::isfinite(burst.scale))
                return false;

            for (float channel : *burst.tint) {
                if (!std::isfinite(channel))
                    return false;
            }

            if (type == "dust_color_transition") {
                burst.endTint = std::array{in.F32(), in.F32(), in.F32()};
                for (float channel : *burst.endTint) {
                    if (!std::isfinite(channel))
                        return false;
                }
            }
        } else if (type == "sculk_charge") {
            burst.sprite = ParticleSprite::SculkCharge;
            burst.roll = in.F32();
            if (!std::isfinite(burst.roll))
                return false;
        } else if (type == "sculk_charge_pop") {
            burst.sprite = ParticleSprite::SculkPop;
        } else if (type == "sculk_soul") {
            burst.sprite = ParticleSprite::SculkSoul;
        } else if (type == "sonic_boom") {
            burst.sprite = ParticleSprite::SonicBoom;
        } else if (type == "sweep_attack") {
            burst.sprite = ParticleSprite::Sweep;
        } else if (type == "shriek") {
            burst.sprite = ParticleSprite::Shriek;
            const auto delay = in.Var();
            if (delay > INT32_MAX)
                return false;

            burst.delay = int(delay);
        } else if (type == "vibration") {
            burst.sprite = ParticleSprite::Vibration;
            VibrationTarget target;
            const auto source = in.String();
            if (source == "minecraft:block") {
                const auto packed = in.U64();
                target.position = {Signed(packed >> 38, 26) + 0.5, Signed(packed, 12) + 0.5,
                                   Signed(packed >> 12, 26) + 0.5};
            } else if (source == "minecraft:entity") {
                target.entity = in.Var();
                target.offset = in.F32();
                if (!std::isfinite(target.offset))
                    return false;
            } else {
                return false;
            }

            const auto ticks = in.Var();
            if (!in.ok || ticks >= INT32_MAX)
                return false;

            target.ticks = static_cast<int>(ticks);
            burst.vibration = target;
        }

        return in.ok;
    }

    namespace {
        bool ReadIngredients(Reader& in, Recipe& recipe, uint32_t count) {
            if (count > in.Remaining() || count > 9)
                return false;

            for (uint32_t i = 0; i < count; ++i) {
                const auto alternatives = in.Var();
                if (alternatives > in.Remaining())
                    return false;

                auto& choices = recipe.ingredients.emplace_back();
                for (uint32_t j = 0; j < alternatives; ++j) {
                    if (!ReadItem(in, choices.emplace_back()))
                        return false;
                }
            }

            return in.ok;
        }

        bool ReadRecipe(Reader& in, Recipe& recipe) {
            recipe.type = in.String();
            recipe.id = in.String();
            if (recipe.type == "minecraft:crafting_shaped") {
                recipe.width = in.Var();
                recipe.height = in.Var();
                if (!recipe.width || !recipe.height || recipe.width > 3 || recipe.height > 3)
                    return false;

                recipe.group = in.String();
                recipe.category = in.Var();
                if (!ReadIngredients(in, recipe, recipe.width * recipe.height) ||
                    !ReadItem(in, recipe.result))
                    return false;

                recipe.notification = in.U8() != 0;
            } else if (recipe.type == "minecraft:crafting_shapeless") {
                recipe.group = in.String();
                recipe.category = in.Var();
                if (!ReadIngredients(in, recipe, in.Var()) || !ReadItem(in, recipe.result))
                    return false;
            } else if (recipe.type.starts_with("minecraft:crafting_special_") ||
                       recipe.type == "minecraft:crafting_decorated_pot") {
                recipe.category = in.Var();
            } else if (recipe.type == "minecraft:smithing_transform" ||
                       recipe.type == "minecraft:smithing_trim") {
                if (!ReadIngredients(in, recipe, 3))
                    return false;

                if (recipe.type == "minecraft:smithing_transform" && !ReadItem(in, recipe.result))
                    return false;
            } else if (recipe.type == "minecraft:stonecutting") {
                recipe.group = in.String();
                if (!ReadIngredients(in, recipe, 1) || !ReadItem(in, recipe.result))
                    return false;
            } else if (recipe.type == "minecraft:smelting" || recipe.type == "minecraft:blasting" ||
                       recipe.type == "minecraft:smoking" || recipe.type == "minecraft:campfire_cooking") {
                recipe.group = in.String();
                recipe.category = in.Var();
                if (!ReadIngredients(in, recipe, 1) || !ReadItem(in, recipe.result))
                    return false;

                recipe.experience = in.F32();
                recipe.duration = in.Var();
            } else {
                return false;
            }

            return in.ok;
        }

        bool MatchIngredient(const Recipe& recipe, int index, std::span<const Slot> stacks,
                             std::vector<std::vector<int>>& used, std::vector<bool>& visited) {
            const auto& choices = recipe.ingredients[index];

            for (size_t slot = 0; slot < stacks.size(); ++slot) {
                const auto& stack = stacks[slot];
                if (visited[slot] || Empty(stack))
                    continue;

                bool match = false;
                for (const auto& choice : choices) {
                    if (choice.id == stack.id && choice.damage == stack.damage) {
                        match = true;
                        break;
                    }
                }

                if (!match)
                    continue;

                visited[slot] = true;
                if (used[slot].size() < size_t(stack.count)) {
                    used[slot].push_back(index);
                    return true;
                }

                // Reassign a previous flexible choice when a later ingredient needs this stack.
                for (auto& previous : used[slot]) {
                    if (MatchIngredient(recipe, previous, stacks, used, visited)) {
                        previous = index;
                        return true;
                    }
                }
            }

            return false;
        }
    }

    void AttackCooldown::Tick(const Slot& held) {
        const int next = Empty(held) ? -1 : held.id;
        // The legacy adapter stores distinct item types (e.g. wool colours) in damage.
        // Actual 1.20.1 durability is in NBT and does not change item identity.
        const int nextVariant = next < 0 || Damageable(next) ? 0 : held.damage;
        if (item != next || variant != nextVariant) {
            item = next;
            variant = nextVariant;
            ticks = 0;
        } else {
            ++ticks;
        }
    }

    bool Recipe::Fits(unsigned side) const {
        if (type == "minecraft:crafting_shaped")
            return width <= side && height <= side;

        return type == "minecraft:crafting_shapeless" && ingredients.size() <= side * side;
    }

    std::array<Slot, 10> Recipe::Preview(unsigned side, size_t cycle) const {
        std::array<Slot, 10> slots{};
        if ((side != 2 && side != 3) || !Fits(side))
            return slots;

        const bool shaped = type == "minecraft:crafting_shaped";
        const unsigned columns = shaped ? width : side;
        const unsigned rows = shaped ? height : side;
        if (!columns || !rows || ingredients.size() > columns * rows)
            return slots;

        const unsigned left = (side - columns) / 2;
        const unsigned top = (side - rows) / 2;
        slots[0] = result;
        for (size_t i = 0; i < ingredients.size(); ++i) {
            const auto& choices = ingredients[i];
            if (choices.empty())
                continue;

            const size_t slot = 1 + (top + i / columns) * side + left + i % columns;
            slots[slot] = choices[cycle % choices.size()];
        }

        return slots;
    }

    bool Recipe::Craftable(std::span<const Slot> stacks) const {
        std::vector<std::vector<int>> used(stacks.size());

        for (size_t i = 0; i < ingredients.size(); ++i) {
            if (ingredients[i].empty())
                continue;

            std::vector<bool> visited(stacks.size());
            if (!MatchIngredient(*this, static_cast<int>(i), stacks, used, visited))
                return false;
        }

        return true;
    }

    namespace {
        bool MatchesSlot(const Recipe& recipe, int index, const Slot& stack) {
            if (index < 0 || size_t(index) >= recipe.ingredients.size())
                return false;

            for (const auto& choice : recipe.ingredients[index]) {
                if (choice.id == stack.id && choice.damage == stack.damage)
                    return true;
            }

            return false;
        }

        void LoomChoices(MenuControls& controls, const Inventory& inventory, const Tags& tags) {
            const auto& inputs = inventory.container;
            if (Empty(inputs[0]) || Empty(inputs[1]))
                return;

            if (const auto tag = SlotNbt(inputs[0])) {
                const auto* block = tag->Find("BlockEntityTag");
                const auto* patterns = block ? block->Find("Patterns") : nullptr;
                if (patterns && patterns->list.size() >= 6)
                    return;
            }

            const auto registry = tags.find("minecraft:banner_pattern");
            if (registry == tags.end())
                return;

            std::string key = "minecraft:no_item_required";
            if (!Empty(inputs[2])) {
                std::string_view suffix = "_banner_pattern";
                const auto name = SlotName(inputs[2]);
                if (!name.starts_with("minecraft:") || !name.ends_with(suffix))
                    return;

                key = "minecraft:pattern_item/" + name.substr(10, name.size() - 10 - suffix.size());
            }

            const auto found = registry->second.find(key);
            if (found == registry->second.end())
                return;

            // The button is an index in the server's tag, not a registry ID.
            for (const auto pattern : found->second) {
                const std::string name(BannerPatternName(pattern));
                if (name.empty()) {
                    controls.choices.clear();
                    return;
                }

                controls.choices.push_back({name, name});
            }
        }
    }

    bool AcceptsMenuItem(WindowKind kind, int slot, const Slot& stack, const RecipeBook& book) {
        if (Empty(stack))
            return false;

        const auto name = SlotName(stack);
        switch (kind) {
        case WindowKind::Grindstone:
            return (slot == 0 || slot == 1) && (Damageable(stack.id) || name == "minecraft:enchanted_book" ||
                                                DescribeItem(stack).enchanted);

        case WindowKind::Cartography:
            if (slot == 0)
                return name == "minecraft:filled_map";

            return slot == 1 &&
                   (name == "minecraft:paper" || name == "minecraft:map" || name == "minecraft:glass_pane");

        case WindowKind::Loom:
            if (slot == 0)
                return name.ends_with("_banner");
            if (slot == 1)
                return name.ends_with("_dye");

            return slot == 2 && name.ends_with("_banner_pattern");

        case WindowKind::Stonecutter:
        case WindowKind::Smithing:
            for (const auto& recipe : book.recipes) {
                const bool validRecipe = kind == WindowKind::Stonecutter
                                             ? recipe.type == "minecraft:stonecutting"
                                             : recipe.type == "minecraft:smithing_transform" ||
                                                   recipe.type == "minecraft:smithing_trim";
                if (validRecipe && MatchesSlot(recipe, slot, stack))
                    return true;
            }

            return false;

        default:
            return false;
        }
    }

    MenuControls ReadMenuControls(const Inventory& inventory, const RecipeBook& book, const Tags& tags,
                                  bool mayBuild) {
        MenuControls controls;
        const auto* menu = WorkstationFor(inventory.kind);
        if (!menu || inventory.Own() != menu->slots)
            return controls;

        const auto& first = inventory.container[0];
        if (Empty(first))
            return controls;

        if (inventory.kind == WindowKind::Lectern) {
            const auto lectern = ReadBook(first);
            controls.mayTakeBook = mayBuild;
            controls.pages = static_cast<int>(lectern.pages.size());

            const int page = inventory.property[0];
            if (page >= 0 && page < controls.pages) {
                const auto& text = lectern.pages[page];
                controls.page = lectern.editable ? text : ChatText(text);
            }
        } else if (inventory.kind == WindowKind::Loom) {
            LoomChoices(controls, inventory, tags);
        } else if (inventory.kind == WindowKind::Stonecutter) {
            for (const auto& recipe : book.recipes) {
                if (recipe.type == "minecraft:stonecutting" && MatchesSlot(recipe, 0, first))
                    controls.choices.push_back({recipe.id, SlotName(recipe.result)});
            }

            std::ranges::stable_sort(controls.choices, {}, &MenuChoice::label);
        }

        return controls;
    }

    void SelectMenuChoice(Inventory& inventory, const RecipeBook& book, int button, std::string_view choice) {
        if (inventory.kind == WindowKind::Stonecutter) {
            const auto recipe = std::ranges::find(book.recipes, choice, &Recipe::id);
            if (recipe == book.recipes.end() || recipe->type != "minecraft:stonecutting" ||
                inventory.Own() != 2 || !MatchesSlot(*recipe, 0, inventory.container[0]))
                return;

            inventory.container[1] = recipe->result;
            inventory.property[0] = button;
        } else if (inventory.kind == WindowKind::Loom && inventory.Own() == 4) {
            if (inventory.property[0] != button)
                inventory.container[3] = {};

            inventory.property[0] = button;
        }
    }

    bool WriteMenuButton(Writer& out, const Inventory& inventory, const MenuControls& controls, int button,
                         std::string_view choice) {
        if (!inventory.window || inventory.window > 127 || button < 0 || button > 127)
            return false;

        if (inventory.kind == WindowKind::Lectern) {
            const int page = inventory.property[0];
            const bool previous = button == 1 && page > 0;
            const bool next = button == 2 && page + 1 < controls.pages;
            const bool take = button == 3 && controls.mayTakeBook;
            if (!previous && !next && !take)
                return false;
        } else {
            if (inventory.kind != WindowKind::Loom && inventory.kind != WindowKind::Stonecutter)
                return false;

            if (size_t(button) >= controls.choices.size() || controls.choices[button].id != choice)
                return false;
        }

        out.U8(inventory.window);
        out.U8(static_cast<uint8_t>(button));
        return true;
    }

    bool RecipeBook::Replace(Reader& in) {
        const auto count = in.Var();
        if (count > in.Remaining() / 3)
            return false;

        std::vector<Recipe> next;
        for (uint32_t i = 0; i < count; ++i) {
            if (!ReadRecipe(in, next.emplace_back()))
                return false;
        }

        if (!in.ok || in.Remaining())
            return false;

        recipes = std::move(next);
        ghost.clear();
        return true;
    }

    bool ReadNames(Reader& in, std::set<std::string>& names) {
        const auto count = in.Var();
        if (count > in.Remaining())
            return false;

        std::set<std::string> next;
        for (uint32_t i = 0; i < count && in.ok; ++i)
            next.insert(in.String());

        if (!in.ok)
            return false;

        names = std::move(next);
        return true;
    }

    bool RecipeBook::Update(Reader& in) {
        const auto mode = in.Var();
        const auto flags = in.Raw(settings.size());
        std::set<std::string> entries;
        std::set<std::string> highlight;

        if (mode > 2 || !ReadNames(in, entries) || (mode == 0 && !ReadNames(in, highlight)) || in.Remaining())
            return false;

        std::ranges::copy(flags, settings.begin());
        if (mode == 0) {
            unlocked = std::move(entries);
            highlighted = std::move(highlight);
        } else if (mode == 1) {
            unlocked.insert(entries.begin(), entries.end());
            highlighted.insert(entries.begin(), entries.end());
        } else {
            for (const auto& entry : entries) {
                unlocked.erase(entry);
                highlighted.erase(entry);
                if (ghost == entry)
                    ghost.clear();
            }
        }

        return true;
    }

    bool PlayState::ReadTags(Reader& in) {
        const auto registries = in.Var();
        if (registries > in.Remaining() / 2)
            return false;

        Tags next;
        for (uint32_t i = 0; i < registries; ++i) {
            auto& registry = next[in.String()];
            const auto count = in.Var();
            if (count > in.Remaining() / 2)
                return false;

            for (uint32_t j = 0; j < count; ++j) {
                auto& values = registry[in.String()];
                const auto length = in.Var();
                if (length > in.Remaining())
                    return false;

                for (uint32_t k = 0; k < length && in.ok; ++k)
                    values.push_back(in.Var());
            }
        }

        if (!in.ok || in.Remaining())
            return false;

        tags = std::move(next);
        return true;
    }
}

namespace perlin::java::v763 {
    namespace {
        bool ReadArgument(Reader& in, CommandNode& node) {
            node.parser = ArgumentName(in.Var());
            if (node.parser.empty())
                return false;

            if (node.parser == "brigadier:double" || node.parser == "brigadier:long" ||
                node.parser == "brigadier:float" || node.parser == "brigadier:integer") {
                const auto bounds = in.U8();
                const size_t width =
                    node.parser == "brigadier:double" || node.parser == "brigadier:long" ? 8 : 4;
                if (bounds & 1)
                    in.Raw(width);
                if (bounds & 2)
                    in.Raw(width);
            } else if (node.parser == "brigadier:string") {
                node.mode = in.Var();
            } else if (node.parser == "minecraft:entity" || node.parser == "minecraft:score_holder") {
                node.mode = in.U8();
            } else if (node.parser == "minecraft:time") {
                node.mode = in.U32();
            } else if (node.parser == "minecraft:resource" || node.parser == "minecraft:resource_key" ||
                       node.parser == "minecraft:resource_or_tag" ||
                       node.parser == "minecraft:resource_or_tag_key") {
                in.String();
            }

            if (node.flags & 16)
                node.suggestions = in.String();

            return in.ok;
        }

        size_t WordEnd(std::string_view command, size_t start) {
            int depth = 0;
            char quote = 0;
            for (size_t i = start; i < command.size(); ++i) {
                const auto c = command[i];
                if (quote) {
                    if (c == '\\')
                        ++i;
                    else if (c == quote)
                        quote = 0;
                } else if (c == '"' || c == 39) {
                    quote = c;
                } else if (c == '[' || c == '{') {
                    ++depth;
                } else if (c == ']' || c == '}') {
                    --depth;
                } else if (c == ' ' && depth == 0) {
                    return i;
                }
            }

            return command.size();
        }
    }

    bool Commands::Read(Reader& in) {
        const auto count = in.Var();
        if (!count || count > in.Remaining() / 2)
            return false;

        std::vector<CommandNode> next;
        for (uint32_t i = 0; i < count; ++i) {
            auto& node = next.emplace_back();
            node.flags = in.U8();
            const auto children = in.Var();
            if (children > in.Remaining())
                return false;

            for (uint32_t j = 0; j < children; ++j) {
                const auto child = in.Var();
                if (!in.ok || child >= count)
                    return false;

                node.children.push_back(child);
            }

            if (node.flags & 8) {
                const auto target = in.Var();
                if (target >= count)
                    return false;

                node.redirect = static_cast<int32_t>(target);
            }

            const auto kind = node.flags & 3;
            if (kind)
                node.name = in.String();

            if (kind == 3 || (kind == 2 && !ReadArgument(in, node)) || !in.ok)
                return false;
        }

        const auto index = in.Var();
        if (!in.ok || in.Remaining() || index >= count)
            return false;

        root = index;
        nodes = std::move(next);
        return true;
    }

    std::pair<std::string, std::string> Commands::SignedArgument(std::string_view command) const {
        if (nodes.empty())
            return {};

        const auto* node = &nodes[root];
        size_t start = 0;
        while (start < command.size()) {
            const auto end = WordEnd(command, start);
            const auto word = command.substr(start, end - start);
            const CommandNode* match = nullptr;
            for (const auto child : node->children) {
                const auto& candidate = nodes[child];
                if ((candidate.flags & 3) == 1 && candidate.name == word) {
                    match = &candidate;
                    break;
                }

                if (!match && (candidate.flags & 3) == 2)
                    match = &candidate;
            }

            if (!match)
                return {};

            if (match->parser == "minecraft:message")
                return {match->name, std::string(command.substr(start))};

            node = match->redirect >= 0 ? &nodes[match->redirect] : match;
            start = command.find_first_not_of(' ', end);
        }

        return {};
    }
}

namespace perlin::java::v763 {
    namespace {
        bool ReadAdvancement(Reader& in, Advancement& entry) {
            if (in.U8())
                entry.parent = in.String();

            if (in.U8()) {
                entry.title = ChatText(in.String());
                entry.description = ChatText(in.String());
                Slot icon;
                if (!ReadItem(in, icon))
                    return false;

                if (!Empty(icon))
                    entry.icon = SlotName(icon);

                const auto frame = in.Var();
                if (frame > static_cast<uint32_t>(AdvancementFrame::Goal))
                    return false;

                entry.frame = static_cast<AdvancementFrame>(frame);
                const auto flags = in.U32();
                entry.toast = (flags & 2) != 0;
                entry.hidden = (flags & 4) != 0;
                if (flags & 1)
                    in.String();

                entry.x = std::floor(in.F32() * 28.f);
                entry.y = std::floor(in.F32() * 27.f);
                if (!std::isfinite(entry.x) || !std::isfinite(entry.y))
                    return false;
            }

            std::set<std::string> criteria;
            if (!ReadNames(in, criteria))
                return false;

            const auto groups = in.Var();
            if (groups > in.Remaining())
                return false;

            for (uint32_t i = 0; i < groups; ++i) {
                const auto count = in.Var();
                if (count > in.Remaining())
                    return false;

                auto& group = entry.requirements.emplace_back();
                for (uint32_t j = 0; j < count && in.ok; ++j)
                    group.push_back(in.String());
            }

            in.U8(); // Telemetry flag
            return in.ok;
        }
    }

    size_t Advancement::CompletedGroups() const {
        size_t completed = 0;
        for (const auto& group : requirements) {
            for (const auto& criterion : group) {
                if (progress.contains(criterion)) {
                    ++completed;
                    break;
                }
            }
        }

        return completed;
    }

    bool Advancement::Complete() const {
        return !requirements.empty() && CompletedGroups() == requirements.size();
    }

    bool PlayState::WriteAdvancementTab(Writer& out, bool open) const {
        if (!open) {
            out.Var(1);
            return true;
        }

        auto root = advancements.find(advancementTab);
        if (root == advancements.end() || !root->second.parent.empty() || root->second.title.empty()) {
            root = std::ranges::find_if(advancements, [](const auto& entry) {
                return entry.second.parent.empty() && !entry.second.title.empty();
            });
        }

        if (root == advancements.end())
            return false;

        out.Var(0);
        out.String(root->first);
        return true;
    }

    AdvancementTree PlayState::BuildAdvancementTree() const {
        AdvancementTree tree;
        std::map<std::string, std::vector<std::string>> children;
        for (const auto& [id, entry] : advancements) {
            if (!entry.parent.empty()) {
                children[entry.parent].push_back(id);
            } else if (!entry.title.empty()) {
                if (id == advancementTab)
                    tree.selected = tree.tabs.size();

                tree.tabs.emplace_back(id, entry.title);
            }
        }

        if (tree.tabs.empty())
            return tree;

        // Only walk nodes reachable from this root. Displayless criteria pass
        // their nearest visible ancestor to their children.
        std::vector<std::pair<std::string, int>> pending;
        pending.emplace_back(tree.tabs[tree.selected].first, -1);
        for (size_t i = 0; i < pending.size(); ++i) {
            auto [id, parent] = pending[i];
            const auto& entry = advancements.at(id);
            if (!entry.title.empty() && (!entry.hidden || entry.Complete())) {
                auto& node = tree.nodes.emplace_back();
                node.parent = parent;
                node.x = entry.x;
                node.y = entry.y;
                node.title = entry.title;
                node.description = entry.description;
                node.icon = entry.icon;
                node.frame = entry.frame;
                node.completed = entry.CompletedGroups();
                node.total = entry.requirements.size();
                parent = static_cast<int>(tree.nodes.size() - 1);
            }

            const auto found = children.find(id);
            if (found != children.end()) {
                for (const auto& child : found->second)
                    pending.emplace_back(child, parent);
            }
        }

        return tree;
    }

    bool PlayState::ReadAdvancements(Reader& in, std::vector<AdvancementNotice>* notices) {
        const bool reset = in.U8() != 0;
        const auto count = in.Var();
        if (count > in.Remaining() / 6)
            return false;

        std::map<std::string, Advancement> added;
        for (uint32_t i = 0; i < count; ++i) {
            const auto id = in.String();
            if (!ReadAdvancement(in, added[id]))
                return false;
        }

        std::set<std::string> removed;
        if (!ReadNames(in, removed))
            return false;

        const auto changes = in.Var();
        if (changes > in.Remaining() / 2)
            return false;

        std::map<std::string, std::map<std::string, int64_t>> updates;
        for (uint32_t i = 0; i < changes; ++i) {
            auto& progress = updates[in.String()];
            const auto criteria = in.Var();
            if (criteria > in.Remaining() / 2)
                return false;

            for (uint32_t j = 0; j < criteria; ++j) {
                const auto key = in.String();
                if (in.U8())
                    progress[key] = int64_t(in.U64());
            }
        }

        if (!in.ok || in.Remaining())
            return false;

        if (reset) {
            advancements.clear();
            advancementTab.clear();
        }

        for (const auto& id : removed)
            advancements.erase(id);

        for (auto& [id, entry] : added)
            advancements.insert_or_assign(id, std::move(entry));

        for (auto& [id, progress] : updates) {
            const auto entry = advancements.find(id);
            if (entry == advancements.end())
                continue;

            auto& current = entry->second;
            current.progress = std::move(progress);
            if (notices && !reset && current.toast && current.Complete())
                notices->push_back({current.frame, current.title});
        }

        return true;
    }
}
